// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "rf_copper.hpp"

#include "board_shapes.hpp"
#include "kr/length_match.hpp"

#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>

namespace kr {
namespace {
using namespace rf;

struct Substrate {
    double h, er, thickness;

    double quarter(double width, double hz) const {
        require(hz > 0 && std::isfinite(hz), "Specify a positive frequency.");
        return 299792458e6 / (4 * hz * std::sqrt(microstrip_effective_er(width, h, thickness, er)));
    }

    // Quasi-static microstrip impedance. Use the same dielectric model as the delay check.
    double impedance(double width) const {
        const double u = width / h;
        const double e = microstrip_effective_er(width, h, thickness, er);
        const double f = 6 + (2 * std::numbers::pi - 6) * std::exp(-std::pow(30.666 / u, 0.7528));
        return 60 / std::sqrt(e) * std::log(f / u + std::sqrt(1 + 4 / (u * u)));
    }

    double taper(double a, double w0, double w1, double t) const {
        // Integrate I1(A sqrt(1-x^2)) / (A sqrt(1-x^2)) by its power series.
        // Normalize the continuous profile to the two requested end impedances.
        auto phi = [a](double x) {
            double integral = x, factor = 1, total = x;
            double power = x;
            for (int k = 1; k <= 32; ++k) {
                power *= 1 - x * x;
                integral = (power + 2 * k * integral) / (2 * k + 1);
                factor *= a * a / (4 * k * (k + 1));
                total += factor * integral;
            }
            return total;
        };
        const double fraction = (1 + phi(2 * t - 1) / phi(1)) / 2;
        const double target = std::lerp(std::log(impedance(w0)), std::log(impedance(w1)), fraction);
        double lo = std::min(w0, w1), hi = std::max(w0, w1);
        for (int i = 0; i < 48; ++i) {
            const double mid = (lo + hi) / 2;
            if (std::log(impedance(mid)) > target) lo = mid;
            else hi = mid;
        }
        return (lo + hi) / 2;
    }
};

Substrate substrate(const KiCadPcb& pcb, const RfPrimitive& p) {
    const auto& stack = pcb.stackup;
    const auto* signal = stack.find_copper(p.layer);
    const auto* ground = stack.find_copper(p.reference_layer);
    auto plies = stack.dielectrics_between(p.layer, p.reference_layer);
    require(stack.has_stackup && pcb.is_outer_copper_layer(p.layer) && signal && ground &&
            signal->thickness_um.value_or(0) > 0 && ground->thickness_um.value_or(0) > 0 &&
            std::abs(signal->copper_order - ground->copper_order) == 1 && !plies.empty(),
            "Specify the outer copper and its adjacent reference layer.");
    double h = 0, inverse = 0;
    for (const auto* d : plies) {
        require(d->thickness_um.value_or(0) > 0 && d->epsilon_r.value_or(0) >= 1,
                "Specify the dielectric thickness and relative permittivity.");
        h += *d->thickness_um;
        inverse += *d->thickness_um / *d->epsilon_r;
    }
    return {h, h / inverse, *signal->thickness_um};
}

struct Pattern {
    std::vector<std::vector<Shape>> pads{1};
    std::vector<RfPort> ports;
    double resistor = 0;
};

Pattern draw(const RfPrimitive& p, Substrate sub) {
    Pattern out;
    const auto w = p.width_um, l = p.length_um, b = p.second_width_um, h = p.branch_um;
    require(!p.reference.empty() && !p.net.empty() && !p.ground.empty() && p.net != p.ground &&
            std::abs(norm(p.axis) - 1) < 1e-10 && w >= 10 && l > w / 2 &&
            p.clearance_um >= 0 && p.edge_um >= 0, "Check the names, axis, width, length and clearance.");
    for (double value : {w, l, b, h, p.gap_um, p.frequency_hz, p.taper_a, p.impedance_ohm, p.clearance_um, p.edge_um})
        require(std::isfinite(value) && value >= 0, "Invalid RF parameter.");
    auto vector = [&](Vec2 v) { return p.axis * v.x + normal(p.axis) * v.y; };
    auto world = [&](Vec2 v) { return snap(p.origin_um + vector(v)); };
    auto polygon = [&](std::vector<Vec2> pts) {
        for (auto& v : pts) v = world(v);
        out.pads.back().push_back(Shape::polygon(std::move(pts)));
    };
    auto rect = [&](double x0, double y0, double x1, double y1) {
        require(x1 > x0 && y1 > y0, "Empty RF strip.");
        polygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
    };
    auto port = [&](Vec2 local, Vec2 dir, double width) {
        const Vec2 c = world(local);
        const auto pad = std::to_string(out.pads.size());
        const auto name = p.reference + "." + std::to_string(out.ports.size() + 1);
        const auto& net = out.pads.size() == 1 ? p.net : p.coupled_net;
        out.ports.push_back({c, vector(dir), width,
                             {name, {{p.reference, pad}, p.layer, net, c}, {{}, p.reference_layer, p.ground, c}}});
    };
    port({}, {-1, 0}, w);
    switch (p.kind) {
    case RfKind::Junction:
    case RfKind::OpenStub:
        require(b >= 10 && b < l && h > w / 2, "Invalid branch.");
        rect(0, -w / 2, l, w / 2);
        rect((l - b) / 2, 0, (l + b) / 2, h);
        port({l, 0}, {1, 0}, w);
        if (p.kind == RfKind::Junction) port({l / 2, h}, {0, 1}, b);
        break;
    case RfKind::Miter: {
        // Douville and James: removed fraction of the full diagonal.
        const double cut = 2 * w * (0.52 + 0.65 * std::exp(-1.35 * w / sub.h));
        const double r = w / 2;
        require(cut < 2 * w && std::min(l, h) > cut - r && h > r, "The miter does not fit.");
        polygon({{0, -r}, {l + r - cut, -r}, {l + r, cut - r}, {l + r, h},
                 {l - r, h}, {l - r, r}, {0, r}});
        port({l, h}, {0, 1}, w);
        break;
    }
    case RfKind::Linear:
    case RfKind::Klopfenstein: {
        const int steps = p.kind == RfKind::Linear ? 1 : 64;
        require(b >= 10 && (steps == 1 || (p.taper_a > 0 && p.taper_a <= 16)), "Invalid taper.");
        std::vector<Vec2> pts;
        for (int i = 0; i <= steps; ++i) {
            const double t = double(i) / steps;
            const double width = i == 0 ? w : i == steps ? b : sub.taper(p.taper_a, w, b, t);
            pts.push_back({l * t, -width / 2});
        }
        for (int i = steps; i >= 0; --i) pts.push_back({pts[i].x, -pts[i].y});
        polygon(std::move(pts));
        port({l, 0}, {1, 0}, b);
        break;
    }
    case RfKind::EdgeCoupled: {
        const double q = sub.quarter(w, p.frequency_hz);
        require(!p.coupled_net.empty() && p.coupled_net != p.net && p.coupled_net != p.ground &&
                p.gap_um >= p.clearance_um + 1 && q > w, "Invalid coupled line.");
        for (double y : {0.0, w + p.gap_um}) {
            if (y != 0) {
                out.pads.emplace_back();
                port({0, y}, {-1, 0}, w);
            }
            rect(0, y - w / 2, q, y + w / 2);
            port({q, y}, {1, 0}, w);
        }
        break;
    }
    case RfKind::BranchLine: {
        require(b >= 10, "Specify the shunt width.");
        const double x = sub.quarter(w, p.frequency_hz), y = sub.quarter(b, p.frequency_hz);
        require(x > b && y > w && l > b / 2, "The branch lines overlap.");
        for (double dy : {0.0, y}) rect(0, dy - w / 2, 2 * l + x, dy + w / 2);
        for (double dx : {l, l + x}) rect(dx - b / 2, 0, dx + b / 2, y);
        port({2 * l + x, 0}, {1, 0}, w);
        port({2 * l + x, y}, {1, 0}, w);
        port({0, y}, {-1, 0}, w);
        break;
    }
    case RfKind::Wilkinson: {
        require(b >= 10 && p.impedance_ohm > 0 && p.gap_um > 0, "Specify the arms, gap and impedance.");
        const double y = (p.gap_um + b) / 2, x = sub.quarter(b, p.frequency_hz) - y;
        require(x > b && l > b / 2 && y > w / 2, "The divider arms overlap.");
        rect(0, -w / 2, l, w / 2);
        rect(l - b / 2, -y - b / 2, l + b / 2, y + b / 2);
        for (double dy : {-y, y}) {
            rect(l, dy - b / 2, l + x, dy + b / 2);
            port({l + x, dy}, {1, 0}, b);
        }
        out.resistor = 2 * p.impedance_ohm;
        break;
    }
    default: throw std::invalid_argument("Unknown RF primitive.");
    }
    return out;
}

std::string metadata(const RfPrimitive& p) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << "1 " << static_cast<int>(p.kind) << ' ' << std::quoted(p.net) << ' '
      << std::quoted(p.layer) << ' ' << std::quoted(p.ground) << ' ' << std::quoted(p.reference_layer)
      << ' ' << p.origin_um.x << ' ' << p.origin_um.y << ' ' << p.axis.x << ' ' << p.axis.y
      << ' ' << p.width_um << ' ' << p.length_um << ' ' << p.second_width_um << ' ' << p.branch_um
      << ' ' << std::quoted(p.coupled_net) << ' ' << p.gap_um << ' ' << p.frequency_hz << ' ' << p.taper_a
      << ' ' << p.impedance_ohm << ' ' << p.clearance_um << ' ' << p.edge_um;
    return s.str();
}

std::string id(const std::string& ref, std::size_t part) {
    return deterministic_zone_uuid("kr_rf_primitive", ref, part);
}

std::string footprint(const RfPrimitive& p, const Pattern& pattern) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6);
    auto xy = [&](Vec2 v) { s << v.x / 1000 << ' ' << v.y / 1000; };
    const auto origin = snap(p.origin_um);
    const auto layer = quote_kicad_string(p.layer);
    s << "(footprint \"RF\" (layer " << layer << ") (uuid \"" << id(p.reference, 0) << "\") (at ";
    xy(origin);
    s << ") (property \"Reference\" " << quote_kicad_string(p.reference)
      << " (at 0 0) (layer \"F.SilkS\") (hide yes)) (property \"kr_rf_primitive\" "
      << quote_kicad_string(metadata(p)) << " (at 0 0) (layer \"F.Fab\") (hide yes))"
      << " (attr smd board_only exclude_from_pos_files exclude_from_bom)";
    for (std::size_t i = 0; i < pattern.pads.size(); ++i) {
        const auto& start = pattern.ports.at(i * 2);
        const auto anchor = snap(start.centre_um + p.axis * (p.width_um / 4));
        const double size = p.width_um / 8000;
        s << "\n (pad \"" << i + 1 << "\" smd custom (at ";
        xy(anchor - origin);
        s << ") (size " << size << ' ' << size << ") (layers " << layer << ") (net "
          << quote_kicad_string(start.em.signal.net) << ") (uuid \"" << id(p.reference, i + 1)
          << "\") (options (clearance outline) (anchor circle)) (primitives";
        for (const auto& polygon : pattern.pads[i]) {
            s << "\n  (gr_poly (pts";
            for (auto v : polygon.pts) {
                s << " (xy ";
                xy(v - anchor);
                s << ')';
            }
            s << ") (width 0) (fill yes))";
        }
        s << "))";
    }
    return s.str() + ")";
}

// Check the actual pad primitives after serialization. KiCad can reorder pads.
double verify(const KiCadPcb& pcb, const RfPrimitive& p, const Pattern& pattern) {
    const auto* fp = pcb.find_footprint(p.reference);
    require(fp && fp->uuid == id(p.reference, 0) && fp->pads.size() == pattern.pads.size() &&
            metadata(read_rf_primitive(pcb, p.reference)) == metadata(p), "The RF footprint changed.");
    const auto nodes = pcb.root.items.at(fp->top_level_index).find_all("pad");
    double area = 0;
    for (std::size_t i = 0; i < pattern.pads.size(); ++i) {
        const auto* pad = pcb.find_pad(p.reference, std::to_string(i + 1));
        require(pad && pad->uuid == id(p.reference, i + 1) && pad->on_layer(p.layer) &&
                pad->net_name == (i ? p.coupled_net : p.net), "The RF pad changed.");
        const auto parts = detail::checked_pad_copper(*pad, nodes.at(static_cast<std::size_t>(pad - fp->pads.data())));
        const auto& expected = pattern.pads[i];
        require(parts.size() == expected.size() + 1 && parts.front().kind == Shape::Kind::Circle &&
                point_in_shape(parts.front().a, parts[1]) &&
                dist_point_polyline_closed(parts.front().a, parts[1].pts) >= parts.front().r,
                "The pad anchor does not fit.");
        std::vector<bool> reached(parts.size());
        reached[0] = true;
        for (std::size_t j = 1; j < parts.size(); ++j) {
            const auto& pts = expected[j - 1].pts;
            require(parts[j].pts.size() == pts.size(), "The polygon changed.");
            for (std::size_t k = 0; k < pts.size(); ++k)
                require(norm(parts[j].pts[k] - pts[k]) <= kZeroGap, "A polygon vertex moved.");
        }
        for (std::size_t pass = 0; pass < parts.size(); ++pass)
            for (std::size_t a = 0; a < parts.size(); ++a)
                if (reached[a])
                    for (std::size_t b = 0; b < parts.size(); ++b)
                        if (!reached[b] && shapes_connect(parts[a], parts[b])) reached[b] = true;
        require(std::all_of(reached.begin(), reached.end(), [](bool v) { return v; }), "A branch lost contact.");
        for (const auto& port : pattern.ports) {
            if (port.em.signal.pad.number != pad->pad_number) continue;
            bool found = false;
            for (const auto& part : parts) {
                if (part.pts.empty()) continue;
                auto a = part.pts.back();
                for (auto b : part.pts) {
                    if (norm((a + b) * 0.5 - port.centre_um) <= 0.001 &&
                        std::abs(norm(b - a) - port.width_um) < 0.002 &&
                        std::abs(dot(b - a, port.outward)) < 0.002 &&
                        dist_point_shape(port.centre_um, part) <= kZeroGap) found = true;
                    a = b;
                }
            }
            require(found, "A port moved or lost contact.");
            bool ground = false;
            for (auto* fill : pcb.filled_polygons_on_layer(p.reference_layer, p.ground))
                if (!fill->is_island && point_in_polygon(port.centre_um, fill->pts_um)) ground = true;
            require(ground, "A port has no return plane.");
        }
        area += solid_union_area(expected);
    }
    return area;
}

}  // namespace

RfPrimitive read_rf_primitive(const KiCadPcb& pcb, const std::string& reference) {
    const auto* fp = pcb.find_footprint(reference);
    require(fp && fp->uuid == id(reference, 0) &&
            std::count_if(pcb.footprints.begin(), pcb.footprints.end(),
                          [&](const auto& part) { return part.reference == reference; }) == 1,
            "Unknown or duplicate RF reference.");
    std::string text;
    for (const auto* prop : pcb.root.items.at(fp->top_level_index).find_all("property"))
        if (prop->atom_at(1) == "kr_rf_primitive") {
            require(text.empty(), "Duplicate RF parameters.");
            text = prop->atom_at(2);
        }
    std::istringstream s(text);
    s.imbue(std::locale::classic());
    RfPrimitive p;
    p.reference = reference;
    int version = 0, kind = 0;
    s >> version >> kind >> std::quoted(p.net) >> std::quoted(p.layer) >> std::quoted(p.ground)
      >> std::quoted(p.reference_layer) >> p.origin_um.x >> p.origin_um.y >> p.axis.x >> p.axis.y
      >> p.width_um >> p.length_um >> p.second_width_um >> p.branch_um >> std::quoted(p.coupled_net)
      >> p.gap_um >> p.frequency_hz >> p.taper_a >> p.impedance_ohm >> p.clearance_um >> p.edge_um;
    require(s && version == 1 && kind >= 0 && kind <= static_cast<int>(RfKind::Wilkinson) &&
            (s >> std::ws).eof(), "Invalid RF parameters.");
    p.kind = static_cast<RfKind>(kind);
    return p;
}

RfPreview preview_rf(const ZoneRefillInput& input, const RfPrimitive& p, const ZoneRefillRunner& runner) {
    auto board = read_kicad_pcb(input.board);
    const auto pattern = draw(p, substrate(board, p));
    if (const auto* prior = board.find_footprint(p.reference)) {
        const auto old = read_rf_primitive(board, p.reference);
        require(!prior->locked && prior->library_id == "RF" && prior->pads.size() ==
                (old.kind == RfKind::EdgeCoupled ? 2u : 1u), "The RF footprint is locked or changed.");
        for (const auto& pad : prior->pads)
            require(!pad.locked && (pad.uuid == id(p.reference, 1) || pad.uuid == id(p.reference, 2)),
                    "The RF pad is locked or changed.");
        KiCadEditSet remove;
        remove.remove_top_level_indices.push_back(prior->top_level_index);
        board = read_kicad_pcb(board.write_with_edits(remove));
    }
    const Copper copper(board);
    const auto layer = copper.mask(p.layer);
    for (std::size_t i = 0; i < pattern.pads.size(); ++i) {
        for (const auto& shape : pattern.pads[i]) {
            require(copper.clear(shape, layer, i ? p.coupled_net : p.net, p.clearance_um, p.edge_um),
                    "Copper or a keepout blocks the RF primitive.");
            if (i)
                for (const auto& other : pattern.pads.front())
                    require(dist_shape_shape(other, shape) >= p.clearance_um, "The coupled lines are too close.");
        }
    }
    KiCadEditSet edits;
    edits.append_raw_elements.push_back(footprint(p, pattern));
    auto checked = refill(input, board.write_with_edits(edits), runner);
    const double area = verify(checked, p, pattern);
    return {std::move(checked.raw_text), pattern.ports, area, pattern.resistor};
}

}  // namespace kr
