// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/coax_launch_synth.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

#include "board_shapes.hpp"
#include "kr/board_audit.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {
namespace {

constexpr double c_um_s = 299792458e6;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

double snap(double um) { return std::round(um * 1000) / 1000; }

const char* name(CoaxConnector kind) {
    switch (kind) {
        case CoaxConnector::SMA_Edge: return "SMA_Edge";
        case CoaxConnector::RP_SMA_Edge: return "RP_SMA_Edge";
        case CoaxConnector::SMA_Vertical: return "SMA_Vertical";
        case CoaxConnector::SMP: return "SMP";
        case CoaxConnector::UFL: return "UFL";
        case CoaxConnector::MHF4: return "MHF4";
        case CoaxConnector::MMCX: return "MMCX";
    }
    throw std::invalid_argument("coax.connector");
}

bool edge(const CoaxDrawing& d) {
    return d.connector == CoaxConnector::SMA_Edge || d.connector == CoaxConnector::RP_SMA_Edge;
}

Box bounds(const CoaxLand& land) {
    const auto a = land.centre_um - land.size_um * 0.5;
    const auto b = land.centre_um + land.size_um * 0.5;
    return {a.x, a.y, b.x, b.y};
}

bool contains(Box outer, Box b) {
    return outer.x0 <= b.x0 && outer.y0 <= b.y0 && outer.x1 >= b.x1 && outer.y1 >= b.y1;
}

bool overlaps(Box a, Box b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

bool dimension(double x) { return x >= 0 && x <= 1e6 && snap(x) == x; }

bool valid(Box b) {
    return b.x0 < b.x1 && b.y0 < b.y1 && dimension(std::abs(b.x0)) && dimension(std::abs(b.x1)) &&
           dimension(std::abs(b.y0)) && dimension(std::abs(b.y1));
}

void validate(const CoaxLaunchSpec& s, CoaxLaunch& r) {
    const auto& d = s.drawing;
    const auto& depths = s.plane_depths_um;
    (void)name(d.connector);
    auto identifier = [](const std::string& text) {
        return !text.empty() && text.find_first_not_of(' ') != std::string::npos &&
               std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= 32 && c < 127; });
    };
    require(identifier(d.drawing_id) && identifier(s.signal) && identifier(s.ground) &&
            identifier(s.reference) && s.signal != s.ground, "coax.identity");
    require(s.er > 1 && s.er <= 20 && s.f_max_hz > 0 && s.f_max_hz <= 1e12 &&
            !depths.empty() && depths.size() <= 31 && depths.size() % 2 == 1, "coax.stackup");
    for (double x : {s.copper_um, s.clearance_um, s.min_mask_web_um, s.edge_clearance_um,
                     s.via_diameter_um, s.via_drill_um, s.min_annulus_um, s.hole_gap_um, s.plating_um,
                     s.taper_length_um, s.line_length_um, d.min_board_um, d.max_board_um, d.mated_height_um})
        require(dimension(x) && x > 0, "coax.dimension");
    for (double x : {s.registration_um, s.mask_margin_um, s.backdrill_um, s.max_protrusion_um,
                     s.headroom_um, s.bend_space_um, s.bulkhead_um, d.bend_radius_um, d.max_bulkhead_um,
                     d.setback_um})
        require(dimension(x), "coax.dimension");
    require(s.taper_length_um >= 0.032 && dimension(s.via_diameter_um / 2) &&
            s.mask_margin_um <= s.clearance_um, "coax.fabrication");
    for (std::size_t i = 0; i < depths.size(); ++i)
        require(dimension(depths[i]) && depths[i] > (i ? depths[i-1] + s.copper_um : 0), "coax.plane_order");
    const double board = depths.back() + 2 * s.copper_um;
    require(board >= d.min_board_um && board <= d.max_board_um, "coax.board_thickness");
    require(valid(s.board_um) && valid(d.access_um) && d.access_um.contains({0, 0}), "coax.envelope");
    r.protrusion_um = std::max(0.0, s.board_um.x0 - d.access_um.x0);
    auto allowed = s.board_um;
    if (edge(d)) {
        require(d.setback_um > 0 && std::abs(s.board_um.x0 + d.setback_um) <= s.registration_um &&
                r.protrusion_um > 0, "coax.edge_setback");
        allowed.x0 -= s.max_protrusion_um;
    }
    require(contains(allowed, d.access_um) && d.mated_height_um <= s.headroom_um &&
            d.bend_radius_um <= s.bend_space_um && s.bulkhead_um <= d.max_bulkhead_um, "coax.access");
    for (auto b : s.keepouts_um) require(valid(b) && !overlaps(d.access_um, b), "coax.keepout");

    const auto& pin = d.pin;
    const bool drilled = pin.drill_um > 0;
    require(pin.centre_um.x == 0 && pin.centre_um.y == 0 &&
            (drilled || d.connector != CoaxConnector::SMA_Vertical) &&
            (!drilled || (!edge(d) && d.connector != CoaxConnector::UFL &&
                          d.connector != CoaxConnector::MHF4)), "coax.pin");
    auto check_hole = [&](double width, double drill) {
        require(width - drill >= 2 * (s.min_annulus_um + s.registration_um) &&
                2 * s.plating_um < drill, "coax.annulus");
    };
    check_hole(s.via_diameter_um, s.via_drill_um);
    auto check_land = [&](const CoaxLand& a) {
        require(valid(bounds(a)) && dimension(a.size_um.x / 2) && dimension(a.size_um.y / 2) &&
                dimension(a.drill_um) && contains(d.access_um, bounds(a)), "coax.land");
        if (a.drill_um > 0) {
            require(a.size_um.x == a.size_um.y, "coax.round_land");
            check_hole(a.size_um.x, a.drill_um);
        }
    };
    check_land(pin);
    auto separate = [&](const CoaxLand& a, const CoaxLand& b) {
        require(!overlaps(bounds(a).inflated(2 * s.mask_margin_um + s.min_mask_web_um), bounds(b)),
                "coax.mask_web");
        if (a.drill_um && b.drill_um)
            require(norm(a.centre_um - b.centre_um) >= (a.drill_um + b.drill_um) / 2 + s.hole_gap_um,
                    "coax.hole_gap");
    };
    bool upper = false, lower = false;
    for (std::size_t i = 0; i < d.shell.size(); ++i) {
        const auto& tab = d.shell[i];
        check_land(tab);
        separate(tab, pin);
        for (std::size_t j = 0; j < i; ++j) separate(tab, d.shell[j]);
        upper |= tab.centre_um.y < 0;
        lower |= tab.centre_um.y > 0;
    }
    require(upper && lower, "coax.shell_return");
    require(s.backdrill_um == 0 || (drilled && s.backdrill_um < board - s.copper_um), "coax.backdrill");
    if (drilled) {
        r.stub_resonance_hz = c_um_s / (4 * (board - s.backdrill_um) * std::sqrt(s.er));
        require(r.stub_resonance_hz > s.f_max_hz, "coax.stub_resonance");
    }
}

void line(const CoaxLaunchSpec& s, CoaxLaunch& r) {
    ImpedanceLayerGeometry g;
    g.topology = ImpedanceTopology::CoplanarWaveguideGround;
    g.copper_thickness_um = s.copper_um;
    g.dielectric_er1 = s.er;
    g.dielectric_h1_um = s.plane_depths_um.front();
    // Prefer a slot near one dielectric height. Search wider slots if the
    // inverse solution is too narrow to etch. Recheck on the output grid.
    const double minimum = std::max(s.clearance_um + s.registration_um, 2 * s.copper_um);
    for (double scale : {0.75, 1.0, 1.5, 2.0, 3.0, 5.0}) {
        g.coplanar_gap_um = snap(std::max(minimum, scale * std::min(500.0, g.dielectric_h1_um)));
        const auto inverse = solve_width_for_z0(g, 50);
        if (!inverse.ok) continue;
        const double width = std::round(inverse.solved_width_um * 500) / 500;
        const auto z = solve_impedance(g, width);
        if (!z.ok || width < s.clearance_um || std::abs(z.z0_ohm - 50) > 0.01) continue;
        r.width_um = width;
        r.gap_um = *g.coplanar_gap_um;
        r.z0_ohm = z.z0_ohm;
        r.effective_er = z.epsilon_eff;
        // Round down so neither coordinate quantization nor a frequency
        // close to a step boundary can open an over-long interval.
        r.pitch_limit_um = std::floor(std::min(1500.0, c_um_s / (10 * s.f_max_hz *
                                                         std::sqrt(z.epsilon_eff))) * 1000) / 1000;
        return;
    }
    throw std::invalid_argument("coax.no_50_ohm_solution");
}

void compensate(const CoaxLaunchSpec& s, CoaxLaunch& r) {
    const auto& pin = s.drawing.pin;
    const auto& depths = s.plane_depths_um;
    const double length = pin.size_um.x, width = pin.size_um.y;
    // Parallel strips see the nearest uncleared plane. Open only enough
    // projected area to approach the capacitance of an equal length of line.
    // Do not count deeper planes again where an upper plane screens them.
    // A plated pin has an annular projection. Its barrel/fringing fields
    // require EM extraction even after all direct plane overlap is gone.
    const double area = pin.drill_um ? std::numbers::pi * (width * width - pin.drill_um * pin.drill_um) / 4
                                     : width * length;
    const double factor = 8.8541878128e-6 * s.er * area / width;
    r.pad_before_pf = factor * width / depths.front();
    r.pad_after_pf = r.pad_before_pf;
    const double excess = r.pad_before_pf - factor * r.width_um / depths.front();
    const double guard = s.clearance_um + s.registration_um;
    for (std::size_t i = 0; i < depths.size(); ++i) {
        const double next = i + 1 == depths.size() ? 0 : 1 / depths[i + 1];
        const double saving = factor * (1 / depths[i] - next);
        const double remaining = excess - (r.pad_before_pf - r.pad_after_pf);
        if (!pin.drill_um && remaining <= saving * 0.001) break;
        const double opening = pin.drill_um ? width : std::min(width, snap(remaining / saving));
        const double relief = pin.drill_um ? guard + snap(guard * depths.front() / depths[i]) : s.registration_um;
        const double half = snap(opening / 2 + relief);
        const std::string layer = next == 0 ? "B.Cu" : "In" + std::to_string(i + 1) + ".Cu";
        r.antipads.push_back({layer, depths[i], {-length/2 - relief, -half, length/2 + relief, half}});
        r.pad_after_pf = std::max(0.0, r.pad_after_pf - saving * std::min(width, 2 * half));
    }
    // A wider pin needs less lateral coupling. Unwind the slot and strip
    // together with zero end slopes. Keep the slot inside the shell contacts.
    double space = 1e6;
    for (const auto& tab : s.drawing.shell)
        space = std::min(space, std::abs(tab.centre_um.y) - tab.size_um.y / 2 - width / 2);
    require(space >= guard, "coax.shell_gap");
    const double pad_gap = std::clamp(snap(r.gap_um * width / r.width_um), guard, space);
    for (int i = 0; i <= 32; ++i) {
        const double t = i / 32.0, u = t * t * (3 - 2 * t);
        const double w = 2 * snap((width + u * (r.width_um - width)) / 2);
        r.taper.push_back({snap(length / 2 + t * s.taper_length_um), w,
                           snap(pad_gap + u * (r.gap_um - pad_gap))});
    }
}

struct Copper {
    Box area;
    std::vector<Vec2> signal, rail;
    double rear_inner = 0;
};

void fence_segment(const CoaxLaunchSpec& s, CoaxLaunch& r, Vec2 a, Vec2 b) {
    const double length = norm(b - a);
    const double min_pitch = std::max(s.via_diameter_um, s.via_drill_um + s.hole_gap_um);
    require(r.pitch_limit_um >= min_pitch && length > 0, "coax.fence_pitch");
    const double count = std::ceil(length / r.pitch_limit_um);
    require(count <= 10000 && length >= count * min_pitch, "coax.fence_pitch");
    for (int i = 0; i <= static_cast<int>(count); ++i) {
        const auto p = a + (b - a) * (i / count);
        const Vec2 v{snap(p.x), snap(p.y)};
        if (i == 0 && !r.fence_um.empty()) continue;
        if (i > 0) {
            const double pitch = norm(v - r.fence_um.back());
            require(pitch + kZeroGap >= min_pitch && pitch <= r.pitch_limit_um + kZeroGap, "coax.fence_pitch");
            r.max_pitch_um = std::max(r.max_pitch_um, pitch);
        }
        r.fence_um.push_back(v);
    }
}

Copper layout(const CoaxLaunchSpec& s, CoaxLaunch& r) {
    const auto& d = s.drawing;
    const auto pin = bounds(d.pin);
    const double radius = s.via_diameter_um / 2;
    const double web = s.clearance_um + s.registration_um;
    const double inset = radius + std::max({web, s.mask_margin_um + s.min_mask_web_um, s.hole_gap_um});
    double left = pin.x0, side = 0;
    for (const auto& tab : d.shell) {
        left = std::min(left, bounds(tab).x0);
        side = std::max(side, std::abs(tab.centre_um.y) + tab.size_um.y / 2);
    }
    const double end = snap(r.taper.back().x_um + s.line_length_um);
    auto sections = r.taper;
    sections.insert(sections.begin(), {pin.x0, d.pin.size_um.y, r.taper.front().gap_um});
    sections.push_back({end, r.width_um, r.gap_um});
    Copper cu;
    cu.signal.push_back({d.pin.drill_um ? 0.0 : pin.x0, pin.y0});
    cu.rail.push_back({left, pin.y0 - r.taper.front().gap_um});
    for (std::size_t i = 1; i < sections.size(); ++i) {
        const auto& t = sections[i];
        const double y = -t.width_um / 2;
        cu.signal.push_back({t.x_um, y});
        cu.rail.push_back({t.x_um, snap(y - t.gap_um)});
        side = std::max(side, -cu.rail.back().y);
    }
    for (std::size_t i = cu.signal.size(); i > 0; --i) {
        const auto p = cu.signal[i-1];
        cu.signal.push_back({p.x, -p.y});
    }
    // Keep both rows outside every aperture and outside the solder lands.
    // A rear bridge closes the ring only where the board continues behind the pin.
    double rear = left;
    for (const auto& a : r.antipads) {
        side = std::max(side, a.cutout_um.y1);
        rear = std::min(rear, a.cutout_um.x0);
    }
    const double y = snap(side + inset);
    const double x = snap(edge(d) ? left + radius : rear - inset);
    const double last = snap(end - radius);
    require(left < last && x < last && s.line_length_um >= s.via_diameter_um, "coax.line_length");
    cu.rear_inner = x + radius;
    if (!edge(d)) left = x - radius;
    cu.rail.front().x = left;
    cu.rail.push_back({end, -y - radius});
    cu.rail.push_back({left, -y - radius});
    cu.area = {snap(left), snap(-y - radius), snap(end), snap(y + radius)};
    require(contains(s.board_um.inflated(-s.edge_clearance_um), cu.area), "coax.board_edge");
    for (auto b : s.keepouts_um) require(!overlaps(cu.area, b), "coax.copper_keepout");
    const auto rail = Shape::polygon(cu.rail);
    require(dist_shape_shape(rail, Shape::polygon(cu.signal)) + kZeroGap >= s.clearance_um,
            "coax.taper_clearance");
    for (const auto& tab : d.shell) {
        const auto b = bounds(tab);
        const double inner = std::abs(tab.centre_um.y) - tab.size_um.y / 2;
        // The inner rail edge is piecewise linear. Test over the entire land.
        require(b.x1 <= end, "coax.shell_return");
        for (std::size_t i = 1; i < sections.size(); ++i) {
            const auto a = cu.rail[i-1], z = cu.rail[i];
            if (b.x0 > z.x || b.x1 < a.x) continue;
            for (double p : {std::max(a.x, b.x0), std::min(z.x, b.x1)})
                require(inner + kZeroGap >= -a.y - (z.y-a.y) * (p-a.x) / (z.x-a.x), "coax.shell_return");
        }
        if (tab.drill_um)
            for (const auto& a : r.antipads)
                require(!overlaps(b.inflated(web), a.cutout_um), "coax.return_cut");
    }
    fence_segment(s, r, {last, -y}, {x, -y});
    if (!edge(d)) fence_segment(s, r, {x, -y}, {x, y});
    else r.fence_um.push_back({x, y});
    fence_segment(s, r, {x, y}, {last, y});
    r.return_web_um = y - radius;
    for (const auto& a : r.antipads) {
        double gap = y - radius - a.cutout_um.y1;
        if (!edge(d)) gap = std::min(gap, a.cutout_um.x0 - cu.rear_inner);
        r.return_web_um = std::min(r.return_web_um, gap);
    }
    require(r.return_web_um + kZeroGap >= web, "coax.return_cut");
    for (const auto& a : r.antipads)
        require(a.cutout_um.x1 + web <= r.taper.back().x_um, "coax.line_return");
    return cu;
}

void ports(const CoaxLaunchSpec& s, const Copper& cu, CoaxLaunch& r) {
    auto& cut = r.cutout;
    cut.box_um = cu.area;
    cut.margin_um = s.edge_clearance_um;
    cut.boundary_padding_um = 2000;
    cut.plating_um = s.plating_um;
    auto add = [&](const char* label, double x, double slot_edge) {
        cut.ports.push_back({label,
            {{s.reference, "1"}, "F.Cu", s.signal, Vec2{x, 0}},
            {{s.reference, "2"}, "F.Cu", s.ground, Vec2{x, snap(-slot_edge - s.clearance_um / 2)}}});
    };
    const auto& pin = s.drawing.pin;
    add("coax", pin.drill_um ? snap((pin.drill_um + pin.size_um.x) / 4) : 0,
        pin.size_um.y / 2 + r.taper.front().gap_um);
    add("line", snap(cu.area.x1 - s.line_length_um / 2), r.width_um / 2 + r.gap_um);
}

std::string footprint(const CoaxLaunchSpec& s, const Copper& cu, const CoaxLaunch& r) {
    const auto& d = s.drawing;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6);
    auto xy = [&](Vec2 p) { out << p.x / 1000 << ' ' << p.y / 1000; };
    std::size_t serial = 0;
    auto uuid = [&] {
        out << " (uuid \"" << deterministic_zone_uuid("coax", d.drawing_id, ++serial) << "\")";
    };
    out << "(footprint \"Coax_" << name(d.connector) << "\" (version 20260206) (generator \"hyperroute\")"
        << " (layer \"F.Cu\")\n (descr " << quote_kicad_string(d.drawing_id) << ")"
        << "\n (property \"Reference\" " << quote_kicad_string(s.reference)
        << " (at 0 0) (layer \"F.SilkS\") (hide yes))\n (attr " << (d.pin.drill_um ? "through_hole" : "smd") << ")";
    auto rect = [&](Box b, const char* layer, bool filled) {
        out << "\n (fp_rect (start ";
        xy({b.x0, b.y0});
        out << ") (end ";
        xy({b.x1, b.y1});
        out << ") (stroke (width " << (filled ? 0.0 : 0.05) << ") (type solid)) (fill "
            << (filled ? "yes" : "no") << ") (layer \"" << layer << "\")";
        uuid();
        out << ')';
    };
    rect(d.access_um, "F.CrtYd", false);
    auto contact = [&](const CoaxLand& pad, int number, bool solder) {
        if (!pad.drill_um) {
            // Keep the aperture local to the drawing even on a long custom pad.
            rect(bounds(pad).inflated(s.mask_margin_um), "F.Mask", true);
            rect(bounds(pad), "F.Paste", true);
            return;
        }
        out << "\n (pad \"" << number << "\" thru_hole circle (at ";
        xy(pad.centre_um);
        out << ") (size ";
        xy(pad.size_um);
        out << ") (drill " << pad.drill_um / 1000 << ") (layers \"*.Cu\"";
        if (solder) out << " \"*.Mask\"";
        out << ')';
        if (solder) out << " (solder_mask_margin " << s.mask_margin_um / 1000 << ')';
        out << " (zone_connect 2)";
        uuid();
        out << ')';
    };
    auto custom = [&](int number, Vec2 anchor, const std::vector<Vec2>& poly) {
        out << "\n (pad \"" << number << "\" smd custom (at ";
        xy(anchor);
        const double size = std::min({s.clearance_um, d.pin.size_um.x, d.pin.size_um.y,
                                      s.via_diameter_um}) / 2000;
        out << ") (size " << size << ' ' << size << ") (layers \"F.Cu\")";
        uuid();
        out << " (options (clearance outline) (anchor circle)) (primitives (gr_poly (pts";
        for (auto p : poly) {
            out << " (xy ";
            xy(p - anchor);
            out << ')';
        }
        out << ") (width 0) (fill yes))))";
    };
    custom(1, {snap(d.pin.size_um.x / 4), 0}, cu.signal);
    auto rail = cu.rail;
    if (!edge(d)) {
        const double inner = rail.front().y;
        rail.front().x = cu.rear_inner;
        rail.push_back({cu.area.x0, -inner + s.clearance_um / 2});
        rail.push_back({cu.rear_inner, -inner + s.clearance_um / 2});
    }
    custom(2, {cu.area.x1 - s.line_length_um / 2, cu.area.y0 + s.via_diameter_um / 2}, rail);
    rail = cu.rail;
    for (auto& p : rail) p.y = -p.y;
    custom(3, {cu.area.x1 - s.line_length_um / 2, cu.area.y1 - s.via_diameter_um / 2}, rail);
    contact(d.pin, 1, true);
    for (const auto& tab : d.shell) contact(tab, tab.centre_um.y < 0 ? 2 : 3, true);
    for (auto v : r.fence_um)
        contact({v, {s.via_diameter_um, s.via_diameter_um}, s.via_drill_um}, v.y <= 0 ? 2 : 3, false);
    auto keepout = [&](const std::string& layer, Box box) {
        out << "\n (zone (net 0) (net_name \"\") (layer \"" << layer << "\")";
        uuid();
        out << " (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.1)"
            << " (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed)"
            << " (footprints allowed)) (polygon (pts";
        for (auto p : Shape::rect(box.x0, box.y0, box.x1, box.y1).pts) {
            out << " (xy ";
            xy(p);
            out << ')';
        }
        out << ")))";
    };
    keepout("F.Cu", cu.area);
    for (const auto& a : r.antipads) keepout(a.layer, a.cutout_um);
    return out.str() + "\n)\n";
}

std::string report(const CoaxLaunchSpec& s, const CoaxLaunch& r) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6);
    auto box = [&](Box b) { out << '[' << b.x0 << ',' << b.y0 << ',' << b.x1 << ',' << b.y1 << ']'; };
    auto point = [&](Vec2 p) { out << '[' << p.x << ',' << p.y << ']'; };
    auto array = [&](const auto& items, auto write) {
        out << '[';
        bool first = true;
        for (const auto& item : items) {
            if (!first) out << ',';
            first = false;
            write(item);
        }
        out << ']';
    };
    out << "{\"schema\":\"kr.coax_launch.v1\",\"connector\":\"" << name(s.drawing.connector)
        << "\",\"drawing\":" << std::quoted(s.drawing.drawing_id)
        << ",\"em_verified\":false,\"f_max_hz\":" << s.f_max_hz << ",\"er\":" << s.er
        << ",\"copper_um\":" << s.copper_um << ",\"plane_depths_um\":";
    array(s.plane_depths_um, [&](double z) { out << z; });
    out << ",\"cpwg\":{\"width_um\":" << r.width_um << ",\"gap_um\":" << r.gap_um
        << ",\"z0_ohm\":" << r.z0_ohm << ",\"effective_er\":" << r.effective_er
        << "},\"pad_before_pf\":" << r.pad_before_pf << ",\"pad_after_pf\":" << r.pad_after_pf
        << ",\"taper\":";
    array(r.taper, [&](CoaxSection t) {
        out << "{\"x_um\":" << t.x_um << ",\"width_um\":" << t.width_um << ",\"gap_um\":" << t.gap_um << '}';
    });
    out << ",\"antipads\":";
    array(r.antipads, [&](const CoaxAntipad& a) {
        out << "{\"layer\":\"" << a.layer << "\",\"depth_um\":" << a.depth_um << ",\"cutout_um\":";
        box(a.cutout_um);
        out << '}';
    });
    out << ",\"mask_margin_um\":" << s.mask_margin_um << ",\"protrusion_um\":" << r.protrusion_um
        << ",\"access_um\":";
    box(s.drawing.access_um);
    out << ",\"backdrill_um\":" << s.backdrill_um << ",\"stub_resonance_hz\":" << r.stub_resonance_hz
        << ",\"return_web_um\":" << r.return_web_um << ",\"pitch_limit_um\":" << r.pitch_limit_um
        << ",\"max_pitch_um\":" << r.max_pitch_um << ",\"via_drill_um\":" << s.via_drill_um
        << ",\"via_diameter_um\":" << s.via_diameter_um << ",\"fence_um\":";
    array(r.fence_um, point);
    out << ",\"cutout\":{\"box_um\":";
    box(*r.cutout.box_um);
    out << ",\"margin_um\":" << r.cutout.margin_um << ",\"plating_um\":" << *r.cutout.plating_um
        << ",\"boundary_padding_um\":" << r.cutout.boundary_padding_um << ",\"ports\":";
    auto terminal = [&](const Em3dTerminal& t) {
        out << "{\"ref\":" << std::quoted(t.pad.reference) << ",\"number\":" << std::quoted(t.pad.number)
            << ",\"layer\":" << std::quoted(t.layer) << ",\"net\":" << std::quoted(t.net) << ",\"at_um\":";
        point(*t.position_um);
        out << '}';
    };
    array(r.cutout.ports, [&](const Em3dPort& p) {
        out << "{\"name\":" << std::quoted(p.name) << ",\"signal\":";
        terminal(p.signal);
        out << ",\"return\":";
        terminal(p.return_conductor);
        out << '}';
    });
    return out.str() + "}}\n";
}

}  // namespace

CoaxLaunch CoaxLaunchSynthesizer::synthesize(const CoaxLaunchSpec& s) {
    CoaxLaunch result;
    validate(s, result);
    line(s, result);
    compensate(s, result);
    const auto copper = layout(s, result);
    ports(s, copper, result);
    result.kicad_mod = footprint(s, copper, result);
    result.json = report(s, result);
    return result;
}

Em3dCutout CoaxLaunchSynthesizer::audit_returns(const CoaxLaunchSpec& s, const KiCadPcb& pcb) {
    auto r = synthesize(s);
    const auto* fp = pcb.find_footprint(s.reference);
    require(fp && fp->layer == "F.Cu" && fp->rotation_deg == 0 &&
            std::count_if(pcb.footprints.begin(), pcb.footprints.end(),
                          [&](const auto& f) { return f.reference == s.reference; }) == 1, "coax.placement");
    const auto& stack = pcb.stackup;
    require(stack.copper_layers.size() == s.plane_depths_um.size() + 1, "coax.stack_changed");
    double depth = 0;
    for (std::size_t i = 0; i < s.plane_depths_um.size(); ++i) {
        const auto& upper = stack.copper_layers[i];
        const auto& lower = stack.copper_layers[i + 1];
        if (i) depth += upper.thickness_um.value_or(0);
        const auto plies = stack.dielectrics_between(upper.canonical_name, lower.canonical_name);
        require(!plies.empty(), "coax.stack_changed");
        for (const auto* ply : plies) {
            require(ply->thickness_um && ply->epsilon_r && std::abs(*ply->epsilon_r - s.er) <= kZeroGap,
                    "coax.stack_changed");
            depth += *ply->thickness_um;
        }
        require(std::abs(upper.thickness_um.value_or(0) - s.copper_um) <= kZeroGap &&
                std::abs(lower.thickness_um.value_or(0) - s.copper_um) <= kZeroGap &&
                std::abs(depth - s.plane_depths_um[i]) <= kZeroGap, "coax.stack_changed");
    }
    auto world = [&](Vec2 p) {
        return Vec2{snap(p.x + fp->position_um.x), snap(p.y + fp->position_um.y)};
    };
    const auto nodes = pcb.root.items.at(fp->top_level_index).find_all("pad");
    std::vector<Shape> rails;
    for (std::size_t i = 0; i < fp->pads.size(); ++i) {
        const auto& p = fp->pads[i];
        if (p.pad_type != "smd" || p.net_name != s.ground || !p.on_layer("F.Cu")) continue;
        auto parts = detail::checked_pad_copper(p, nodes.at(i));
        require(parts.size() == 2 && parts.back().kind == Shape::Kind::Polygon, "coax.rail");
        rails.push_back(std::move(parts.back()));
    }
    require(rails.size() == 2, "coax.rail");
    auto on_rail = [&](Vec2 p) {
        return std::any_of(rails.begin(), rails.end(), [&](const Shape& a) { return point_in_shape(p, a); });
    };
    std::vector<Vec2> bonds;
    auto bond = [&](Vec2 p, double drill) {
        require(on_rail(p), "coax.shell_return");
        if (!drill) return;
        require(std::any_of(fp->pads.begin(), fp->pads.end(), [&](const auto& pad) {
            return pad.pad_type == "thru_hole" && pad.net_name == s.ground &&
                   norm(pad.position_um - p) <= kZeroGap && std::abs(pad.drill_um - drill) <= kZeroGap;
        }), "coax.missing_bond");
        bonds.push_back(p);
    };
    for (const auto& tab : s.drawing.shell) bond(world(tab.centre_um), tab.drill_um);
    for (auto v : r.fence_um) bond(world(v), s.via_drill_um);

    // Require one non-island fill per layer to join all bonds and cover the
    // entire uniform feed. Testing endpoints alone would miss a narrow slot.
    const auto start = world({r.taper.back().x_um, 0});
    const auto end = world({r.cutout.box_um->x1, 0});
    for (std::size_t i = 0; i < s.plane_depths_um.size(); ++i) {
        const auto& layer = stack.copper_layers[i + 1].canonical_name;
        const auto fills = pcb.filled_polygons_on_layer(layer, s.ground);
        if (i < r.antipads.size()) {
            for (const auto* fill : fills)
                require(!point_in_polygon(world({0, 0}), fill->pts_um), "coax.antipad_filled");
        }
        auto connected = [&](const KiCadFilledPolygon* fill) {
            const auto& pts = fill->pts_um;
            if (fill->is_island || pts.size() < 3 || !point_in_polygon(start, pts)) return false;
            auto previous = pts.back();
            for (auto p : pts) {
                if (dist_segment_segment(start, end, previous, p) < r.width_um / 2) return false;
                previous = p;
            }
            return std::all_of(bonds.begin(), bonds.end(), [&](Vec2 p) { return point_in_polygon(p, pts); });
        };
        require(std::any_of(fills.begin(), fills.end(), connected), "coax.plane_return");
    }
    auto& box = *r.cutout.box_um;
    const auto a = world({box.x0, box.y0}), b = world({box.x1, box.y1});
    box = {a.x, a.y, b.x, b.y};
    for (auto& port : r.cutout.ports) {
        port.signal.position_um = world(*port.signal.position_um);
        port.return_conductor.position_um = world(*port.return_conductor.position_um);
    }
    return r.cutout;
}

}  // namespace kr
