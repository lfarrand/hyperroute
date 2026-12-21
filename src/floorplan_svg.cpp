// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/place_route_loop.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

std::string xml(std::string_view text) {
    std::string result;
    for (char c : text) {
        switch (c) {
            case '&': result += "&amp;"; break;
            case '<': result += "&lt;"; break;
            case '>': result += "&gt;"; break;
            default: result += static_cast<unsigned char>(c) < 32 ? ' ' : c;
        }
    }
    return result;
}

// SVG uses the board's Y-down coordinates. Round to whole micrometres.
double coord(double x) {
    const double v = std::round(x);
    return v == 0 ? 0 : v;
}

void rect(std::ostream& out, Box b, std::string_view attributes) {
    out << "<rect x=\"" << coord(b.x0) << "\" y=\"" << coord(b.y0)
        << "\" width=\"" << coord(b.x1) - coord(b.x0)
        << "\" height=\"" << coord(b.y1) - coord(b.y0) << "\" " << attributes << "/>\n";
}

void shape(std::ostream& out, const Shape& s) {
    if (s.kind == Shape::Kind::Polygon) {
        out << "<polygon points=\"";
        for (auto p : s.pts) out << coord(p.x) << "," << coord(p.y) << " ";
        out << "\"/>\n";
    } else if (s.kind == Shape::Kind::Circle) {
        out << "<circle cx=\"" << coord(s.a.x) << "\" cy=\"" << coord(s.a.y)
            << "\" r=\"" << coord(s.r) << "\"/>\n";
    } else {
        out << "<line x1=\"" << coord(s.a.x) << "\" y1=\"" << coord(s.a.y)
            << "\" x2=\"" << coord(s.b.x) << "\" y2=\"" << coord(s.b.y)
            << "\" stroke-linecap=\"round\" stroke-width=\"" << std::max(90.0, coord(2 * s.r)) << "\"/>\n";
    }
}

Box bounds(const PlacementPart& part) {
    Box b = part.active_courtyard().bbox_um;
    if (b.empty()) {
        for (const auto& pad : part.pads) {
            for (const auto& s : pad.copper_shapes_world) b.add(s.bbox());
            b.add(Shape::circle(pad.position_um, pad.drill_um / 2).bbox());
        }
    }
    if (b.empty()) b.add(Vec2{part.x_um, part.y_um});
    return b.inflated(100);
}

const char* colour(RegionKind kind) {
    switch (kind) {
        case RegionKind::Power: return "#b94418";
        case RegionKind::Digital: return "#165bb4";
        case RegionKind::AnalogRf: return "#06735c";
        case RegionKind::Mixed: return "#7646ac";
        case RegionKind::Other: return "#596574";
    }
    return "#596574";
}

}  // namespace

std::string format_floorplan_svg(const PlacementBoard& placement, const InferBoard& board,
                                 const RegionInferReport& regions, const FloorplanSpec& floorplan) {
    // Both adapters preserve footprint order. References alone need not be unique.
    if (board.parts.size() != placement.parts.size()) throw std::invalid_argument("Preview part count mismatch");
    Box page = placement.outline_bbox();
    std::vector<Box> boxes;
    for (const auto& part : placement.parts) {
        boxes.push_back(bounds(part));
        page.add(boxes.back());
    }
    std::vector<std::pair<std::string, Box>> fences;
    for (const auto& block : floorplan.blocks) {
        if (!block.hard_fence_um) continue;
        const Box b = block.hard_fence_um->to_box();
        // Placer fences use Y-up.
        fences.emplace_back(block.name, Box{b.x0, -b.y1, b.x1, -b.y0});
        page.add(fences.back().second);
    }
    if (page.empty()) page = {0, 0, 20000, 10000};

    std::map<std::string, std::vector<const DiscoveredRegion*>> domains;
    std::size_t columns = 38;
    for (const auto& r : regions.regions) {
        const auto domain = r.domain_label.empty() ? region_kind_name(r.kind) : r.domain_label;
        domains[domain].push_back(&r);
        columns = std::max({columns, domain.size(), r.name.size() + 12});
    }
    const double row = std::max(2400.0, (page.x1 - page.x0) / 40);
    const double x = page.x1 + row;
    const double height = std::max(page.y1 - page.y0, row * static_cast<double>(domains.size() + regions.regions.size() + 3));
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(0);
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"" << coord(page.x0 - row) << " "
        << coord(page.y0 - row) << " " << coord(x - page.x0 + row * (2 + 0.55 * static_cast<double>(columns)))
        << " " << coord(height + 2 * row) << "\" font-family=\"sans-serif\" font-size=\"" << coord(row * .65)
        << "\">\n<title>Functional regions at input positions</title>\n"
        << "<defs><pattern id=\"back\" width=\"600\" height=\"600\" patternUnits=\"userSpaceOnUse\">"
           "<path d=\"M0 600L600 0\" stroke=\"#516175\" stroke-width=\"100\"/></pattern></defs>\n"
        << "<g class=\"board\" fill=\"#f4f7fa\" stroke=\"#253448\" stroke-width=\"120\">\n";
    for (const auto& poly : placement.outlines) shape(out, Shape::polygon(poly));
    out << "<g class=\"cutouts\" fill=\"white\">\n";
    for (const auto& cut : placement.cutouts) shape(out, cut);
    out << "</g></g>\n";
    for (const auto& [name, box] : fences) {
        out << "<g class=\"fence\" fill=\"none\" stroke=\"#20242c\" stroke-width=\"150\""
               " stroke-dasharray=\"800 400\"><title>" << xml(name) << "</title>";
        rect(out, box, "");
        out << "</g>\n";
    }

    double y = page.y0;
    auto legend = [&](const std::string& text, const char* ink) {
        y += row;
        out << "<text x=\"" << coord(x) << "\" y=\"" << coord(y) << "\" fill=\"" << ink << "\">"
            << xml(text) << "</text>\n";
    };
    legend("Hatch = back   Dashes = DNP", "#253448");
    legend("Black dashes = hard fence", "#253448");
    std::vector<std::size_t> numbers(boxes.size());
    std::vector<const char*> inks(boxes.size(), "#596574");
    std::size_t number = 0;
    for (const auto& [domain, group] : domains) {
        legend(domain, "#253448");
        for (const auto* r : group) {
            const auto ink = colour(r->kind);
            const std::string title = std::to_string(++number) + ". " + r->name;
            legend(title, ink);
            Box envelope;
            for (auto i : r->member_indices) {
                envelope.add(boxes.at(i));
                numbers[i] = number;
                inks[i] = ink;
            }
            if (envelope.empty()) continue;
            out << "<g class=\"envelope\" fill=\"" << ink << "\" stroke=\"" << ink
                << "\" stroke-width=\"70\"><title>" << xml(title) << "</title>";
            rect(out, envelope.inflated(300), "fill-opacity=\"0.09\"");
            out << "</g>\n";
        }
    }
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& part = placement.parts[i];
        const bool back = part.side == PlacementSide::Back;
        const bool dnp = board.parts[i].is_dnp;
        out << "<g class=\"" << (back ? "back" : "front") << (dnp ? " dnp" : "")
            << "\" stroke=\"" << inks[i] << "\" stroke-width=\"90\" fill=\""
            << (back ? "url(#back)" : "white") << "\"" << (dnp ? " stroke-dasharray=\"220 160\"" : "")
            << "><title>" << xml(board.parts[i].refdes) << "</title>\n";
        const auto& shapes = part.active_courtyard().shapes_world;
        if (shapes.empty()) rect(out, boxes[i], "");
        for (const auto& s : shapes) shape(out, s);
        out << "</g>\n";
        if (numbers[i]) {
            out << "<text x=\"" << coord(part.x_um) << "\" y=\"" << coord(part.y_um)
                << "\" font-size=\"800\" text-anchor=\"middle\" fill=\"" << inks[i] << "\">"
                << numbers[i] << "</text>\n";
        }
    }
    out << "<g class=\"holes\" fill=\"white\" stroke=\"#253448\" stroke-width=\"60\">\n";
    for (const auto& part : placement.parts) {
        for (const auto& pad : part.pads) {
            if (pad.drill_um > 0) shape(out, Shape::circle(pad.position_um, pad.drill_um / 2));
        }
    }
    out << "</g>\n</svg>\n";
    return out.str();
}

}  // namespace kr
