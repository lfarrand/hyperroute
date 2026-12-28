// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// One page about one finding, as SVG (plan item 382). The page uses only the finding and the board file.
#include "kr/finding_order.hpp"

#include "board_shapes.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

namespace kr {
namespace {

constexpr int kWidth = 1200, kMargin = 30, kPanel = 560, kPanelTop = 150;
constexpr std::size_t kLineChars = 108, kMaxChars = 1200;

const char* group_colour(FindingGroup group) {
    switch (group) {
        case FindingGroup::CannotWork: return "#b3261e";
        case FindingGroup::Unreliable: return "#8a5300";
        case FindingGroup::QualityOrCost: return "#3f5f7f";
    }
    return "#b3261e";
}

// Whole micrometres give the same bytes on each computer.
std::string um(double v) { return std::to_string(std::llround(std::clamp(v, -1e9, 1e9))); }
std::string xy(Vec2 p) { return um(p.x) + "," + um(p.y); }

std::string polygon(const std::vector<Vec2>& points) {
    std::string o = "<polygon points=\"";
    for (std::size_t i = 0; i < points.size(); ++i) o += (i ? " " : "") + xy(points[i]);
    return o + "\"/>\n";
}

std::string line(Vec2 a, Vec2 b, double width) {
    return "<line x1=\"" + um(a.x) + "\" y1=\"" + um(a.y) + "\" x2=\"" + um(b.x) + "\" y2=\"" + um(b.y) +
           "\" stroke-width=\"" + um(width) + "\"/>\n";
}

std::string circle(Vec2 c, double r) {
    return "<circle cx=\"" + um(c.x) + "\" cy=\"" + um(c.y) + "\" r=\"" + um(r) + "\"/>\n";
}

std::string draw(const Shape& s) {
    if (s.kind == Shape::Kind::Circle) return circle(s.a, s.r);
    if (s.kind == Shape::Kind::Polygon) return polygon(s.pts);
    const Vec2 d = s.b - s.a;
    const double length = norm(d);
    if (length < 1e-6) return circle(s.a, s.r);
    const Vec2 side{-d.y / length * s.r, d.x / length * s.r};
    const Vec2 ahead = d * (s.r / length);
    // Two arcs of 90 degrees for each end. One arc of 180 degrees becomes flat if its rounded chord is too short.
    const std::string arc = " A" + um(s.r) + " " + um(s.r) + " 0 0 1 ";
    return "<path d=\"M" + xy(s.a + side) + arc + xy(s.a - ahead) + arc + xy(s.a - side) + " L" + xy(s.b - side) + arc +
           xy(s.b + ahead) + arc + xy(s.b + side) + " Z\"/>\n";
}

// The part of a polygon in a box. A concave polygon can get edges of zero width on the box, which a fill does not show.
std::vector<Vec2> clip(std::vector<Vec2> points, const Box& box) {
    const auto cut = [&](auto inside, auto cross) {
        std::vector<Vec2> out;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec2 a = points[i], b = points[(i + 1) % points.size()];
            if (inside(a)) out.push_back(a);
            if (inside(a) != inside(b)) out.push_back(cross(a, b));
        }
        points = std::move(out);
    };
    const auto at_x = [](double x) { return [x](Vec2 a, Vec2 b) { return Vec2{x, a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x)}; }; };
    const auto at_y = [](double y) { return [y](Vec2 a, Vec2 b) { return Vec2{a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y), y}; }; };
    cut([&](Vec2 p) { return p.x >= box.x0; }, at_x(box.x0));
    cut([&](Vec2 p) { return p.x <= box.x1; }, at_x(box.x1));
    cut([&](Vec2 p) { return p.y >= box.y0; }, at_y(box.y0));
    cut([&](Vec2 p) { return p.y <= box.y1; }, at_y(box.y1));
    return points;
}

double width(const Box& b) { return b.x1 - b.x0; }
double height(const Box& b) { return b.y1 - b.y0; }
Vec2 center(const Box& b) { return {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}; }
bool overlap(const Box& a, const Box& b) { return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1; }

Box square(Vec2 c, double half) { return {c.x - half, c.y - half, c.x + half, c.y + half}; }

// Text in the coordinates of the page. `text` is not escaped yet.
std::string words(int x, int y, int size, std::string_view attributes, std::string_view text) {
    return "<text x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(y) + "\" font-size=\"" + std::to_string(size) +
           "\"" + (attributes.empty() ? "" : " ") + std::string(attributes) + ">" + finding_text(text) + "</text>\n";
}

std::string label(Vec2 p, double size, std::string_view text) {
    return "<text x=\"" + um(p.x) + "\" y=\"" + um(p.y) + "\" font-size=\"" + um(size) + "\">" + finding_text(text) +
           "</text>\n";
}

// Count characters, not bytes, and do not cut in a character.
std::size_t characters(std::string_view s) {
    return static_cast<std::size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (c & 0xC0) != 0x80; }));
}
std::size_t cut_at(std::string_view s, std::size_t count) {
    std::size_t i = 0;
    for (; i < s.size(); ++i)
        if ((s[i] & 0xC0) != 0x80 && count-- == 0) break;
    return i;
}

std::string shortened(std::string_view text, std::size_t count) {
    const std::size_t all = characters(text);
    if (all <= count) return std::string(text);
    return std::string(text.substr(0, cut_at(text, count))) + " [" + std::to_string(all - count) + " more characters]";
}

std::vector<std::string> wrap(std::string_view text, std::size_t count) {
    std::vector<std::string> lines;
    while (characters(text) > count) {
        std::size_t end = cut_at(text, count);
        if (const auto space = text.substr(0, end).rfind(' '); space != std::string_view::npos && space > 0) end = space;
        lines.emplace_back(text.substr(0, end));
        text.remove_prefix(end);
        if (text.starts_with(' ')) text.remove_prefix(1);
    }
    lines.emplace_back(text);
    return lines;
}

// 1, 2 or 5 times a power of ten, and not more than `limit_um`.
double round_length(double limit_um) {
    double step = std::pow(10.0, std::floor(std::log10(limit_um)));
    for (double factor : {5.0, 2.0})
        if (step * factor <= limit_um) return step * factor;
    return step;
}

struct Panel {
    int x;
    Box view;  // a square of the board
    double unit() const { return width(view) / kPanel; }  // board micrometres for one pixel of the page

    std::string open(std::string_view id) const {
        return "<svg id=\"" + std::string(id) + "\" x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(kPanelTop) +
               "\" width=\"" + std::to_string(kPanel) + "\" height=\"" + std::to_string(kPanel) + "\" viewBox=\"" +
               um(view.x0) + " " + um(view.y0) + " " + um(width(view)) + " " + um(width(view)) + "\">\n" +
               "<rect x=\"" + um(view.x0) + "\" y=\"" + um(view.y0) + "\" width=\"" + um(width(view)) + "\" height=\"" +
               um(width(view)) + "\" fill=\"#ffffff\"/>\n";
    }
    // The scale is below the panel, so it does not hide copper.
    std::string scale() const {
        const double length = round_length(width(view) * 0.4);
        const int px = static_cast<int>(std::lround(length / unit())), y = kPanelTop + kPanel + 20;
        const std::string path = "<path d=\"M" + std::to_string(x) + " " + std::to_string(y - 6) + " v12 m0 -6 h" +
                                 std::to_string(px) + " m0 -6 v12\" fill=\"none\" stroke=\"#1f2933\" stroke-width=\"2\"/>\n";
        return path + words(x + px + 10, y + 5, 14, "class=\"scale\"", finding_value(length / 1000.0, "mm"));
    }
};

// The copper layer of the picture. A finding on the mask or the silkscreen shows the copper of its side.
std::string copper_layer(const KiCadPcb& pcb, const FindingRecord& f, const KiCadPad* pad) {
    const auto names = pcb.copper_layer_names();
    const auto known = [&](const std::string& n) { return std::find(names.begin(), names.end(), n) != names.end(); };
    if (known(f.layer)) return f.layer;
    if (f.layer.starts_with("B.") && known("B.Cu")) return "B.Cu";
    if (f.layer.starts_with("F.") && known("F.Cu")) return "F.Cu";
    if (pad && !pad->copper_layers.empty() && known(pad->copper_layers.front())) return pad->copper_layers.front();
    return names.empty() ? std::string() : names.front();
}

const KiCadPad* finding_pad(const KiCadPcb& pcb, const FindingRecord& f) {
    const KiCadPad* best = nullptr;
    if (f.reference.empty() || f.pad.empty() || !f.position_um) return best;
    // Pads can have one number. Take the pad that is nearest to the position of the finding.
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            if (pad.footprint_ref == f.reference && pad.pad_number == f.pad &&
                (!best || norm(pad.position_um - *f.position_um) < norm(best->position_um - *f.position_um)))
                best = &pad;
    return best;
}

using PadShapes = std::map<const KiCadPad*, detail::ExactPadGeom>;

std::string outline(const std::vector<detail::BoardEdge>& edges, double width) {
    std::string o = "<g class=\"edge\" fill=\"none\" stroke=\"#1f2933\" stroke-linecap=\"round\" stroke-width=\"" + um(width) + "\">\n";
    for (const auto& e : edges) {
        o += "<path d=\"M" + xy(e.a);
        if (e.mid) {
            KiCadArc arc;
            arc.start_um = e.a;
            arc.mid_um = *e.mid;
            arc.end_um = e.b;
            for (int i = 1; i < 24; ++i) o += " L" + xy(arc.point_at(i / 24.0));
        }
        o += " L" + xy(e.b) + "\"/>\n";
    }
    return o + "</g>\n";
}

std::string pads_of(const KiCadPcb& pcb, const PadShapes& shapes, const std::string& layer, const Box& view, std::string_view fill,
                    const auto& use) {
    std::string o = "<g class=\"pads\" fill=\"" + std::string(fill) + "\">\n";
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads) {
            const auto it = shapes.find(&pad);
            if (it == shapes.end() || !pad.on_layer(layer) || !overlap(it->second.bbox, view) || !use(pad)) continue;
            for (const auto& s : it->second.shapes) o += draw(s);
        }
    return o + "</g>\n";
}

// The labels of a picture. A label does not go on a different label.
struct Labels {
    std::vector<Box> used;

    bool add(std::string& out, Vec2 p, double size, const std::string& text, bool always = false) {
        const double half = 0.31 * size * static_cast<double>(characters(text));
        const Box box{p.x - half, p.y - 0.8 * size, p.x + half, p.y + 0.1 * size};
        if (!always && std::any_of(used.begin(), used.end(), [&](const Box& b) { return overlap(b, box); })) return false;
        used.push_back(box);
        out += label(p, size, text);
        return true;
    }
};

std::string mark(Vec2 p, double radius, double width, std::string_view id) {
    return "<g id=\"" + std::string(id) + "\" fill=\"none\" stroke=\"#d5001c\" stroke-width=\"" + um(width) + "\">\n" + circle(p, radius) + "</g>\n";
}

std::string board_panel(const KiCadPcb& pcb, const Panel& panel, const PadShapes& shapes,
                        const std::vector<detail::BoardEdge>& edges, const std::string& layer, const JoinedFinding& row,
                        const FindingRecord& f, const Box& window) {
    const double px = panel.unit();
    std::string o = panel.open("board");
    o += pads_of(pcb, shapes, layer, panel.view, "#8795a5", [](const KiCadPad&) { return true; });
    o += outline(edges, 1.5 * px);
    o += "<g class=\"joined\" fill=\"#d5001c\">\n";
    for (const auto& m : row.findings)
        if (&m != &f && m.position_um) o += circle(*m.position_um, 3 * px);
    o += "</g>\n<g class=\"window\" fill=\"none\" stroke=\"#d5001c\">\n" +
         [&] {
             const Vec2 a{window.x0, window.y0}, b{window.x1, window.y0}, c{window.x1, window.y1}, d{window.x0, window.y1};
             return line(a, b, px) + line(b, c, px) + line(c, d, px) + line(d, a, px);
         }() +
         "</g>\n";
    const Vec2 p = *f.position_um;
    o += "<g class=\"cross\" stroke=\"#d5001c\">\n";
    for (const Vec2 d : {Vec2{1, 0}, Vec2{-1, 0}, Vec2{0, 1}, Vec2{0, -1}}) o += line(p + d * (16 * px), p + d * (40 * px), 3 * px);
    o += "</g>\n" + mark(p, 16 * px, 3 * px, "board-mark");
    return o + "</svg>\n";
}

std::string near_panel(const KiCadPcb& pcb, const Panel& panel, const PadShapes& shapes,
                       const std::vector<detail::BoardEdge>& edges, const std::string& layer, const FindingRecord& f,
                       const KiCadPad* target, std::string& note) {
    const Box& view = panel.view;
    const double px = panel.unit();
    const auto own = [&](const std::string& net) { return !f.net.empty() && net == f.net; };
    std::string o = panel.open("copper");
    // The copper of the finding's net has a different colour.
    for (const bool same : {false, true}) {
        o += std::string("<g class=\"zones\" fill=\"") + (same ? "#f6cf9b" : "#d6e3ef") + "\">\n";
        for (const auto& zone : pcb.zones)
            for (const auto& fill : zone.filled_polygons) {
                if (fill.layer != layer || own(zone.net_name) != same || fill.pts_um.size() < 3) continue;
                const auto points = clip(fill.pts_um, view);
                if (points.size() >= 3) o += polygon(points);
            }
        o += std::string("</g>\n<g class=\"tracks\" stroke-linecap=\"round\" fill=\"none\" stroke=\"") + (same ? "#e08a1e" : "#7fa3c4") + "\">\n";
        const auto track = [&](Vec2 a, Vec2 b, double width) {
            Box box;
            box.add(a);
            box.add(b);
            if (overlap(box.inflated(width / 2), view)) o += line(a, b, width);
        };
        for (const auto& s : pcb.segments)
            if (s.layer == layer && own(s.net_name) == same) track(s.start_um, s.end_um, s.width_um);
        for (const auto& arc : pcb.arcs)
            if (arc.layer == layer && own(arc.net_name) == same)
                for (const auto& c : arc.chords()) track(c.start_um, c.end_um, c.width_um);
        o += "</g>\n";
        o += pads_of(pcb, shapes, layer, view, same ? "#c46a00" : "#4b7199", [&](const KiCadPad& p) { return own(p.net_name) == same; });
        o += std::string("<g class=\"vias\" fill=\"") + (same ? "#c46a00" : "#4b7199") + "\">\n";
        for (const auto& v : pcb.vias)
            if (own(v.net_name) == same && v.spans_layer(layer) && overlap(square(v.position_um, v.size_um / 2), view))
                o += circle(v.position_um, v.size_um / 2);
        o += "</g>\n";
    }
    // The pad of the finding: a red edge around all pieces of its shape.
    const bool target_here = target && shapes.contains(target) && target->on_layer(layer);
    if (target_here) {
        const auto& pieces = shapes.at(target).shapes;
        o += "<g id=\"pad\" fill=\"#d5001c\" stroke=\"#d5001c\" stroke-width=\"" + um(6 * px) + "\">\n";
        for (const auto& s : pieces) o += draw(s);
        o += std::string("</g>\n<g fill=\"") + (own(target->net_name) ? "#c46a00" : "#4b7199") + "\">\n";
        for (const auto& s : pieces) o += draw(s);
        o += "</g>\n";
    }
    o += "<g class=\"holes\" fill=\"#ffffff\" stroke=\"#8795a5\" stroke-width=\"" + um(px) + "\">\n";
    for (const auto& v : pcb.vias)
        if (v.spans_layer(layer) && overlap(square(v.position_um, v.drill_um / 2), view)) o += circle(v.position_um, v.drill_um / 2);
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            if (pad.drill_um > 0 && overlap(square(pad.position_um, pad.drill_um / 2), view)) o += circle(pad.position_um, pad.drill_um / 2);
    o += "</g>\n" + outline(edges, 2 * px);

    // First the number of the finding's pad and the name of its part, then the other numbers and names.
    Labels labels;
    std::string numbers, names;
    int hidden = 0;
    const auto number = [&](const KiCadPad& pad) {
        const Box& box = shapes.at(&pad).bbox;
        const std::string text = shortened(pad.pad_number, 8);
        const double letters = 0.62 * static_cast<double>(characters(text));
        if (letters == 0.0) return;
        const double size = std::clamp(std::min({height(box) * 0.8, width(box) * 0.9 / letters, std::min(pad.size_um.x, pad.size_um.y)}),
                                       9 * px, 26 * px);
        const Vec2 c = center(box);
        if (!labels.add(numbers, {c.x, c.y + size * 0.35}, size, text)) ++hidden;
    };
    const auto name = [&](const KiCadFootprint& fp, bool always) {
        Box part;
        for (const auto& pad : fp.pads)
            if (const auto it = shapes.find(&pad); it != shapes.end() && pad.on_layer(layer) && overlap(it->second.bbox, view))
                part.add(it->second.bbox);
        if (part.empty() || fp.reference.empty()) return;
        const double size = 17 * px, x = std::clamp((part.x0 + part.x1) / 2, view.x0 + 40 * px, view.x1 - 40 * px);
        const auto at = [&](double y) { return Vec2{x, std::clamp(y, view.y0 + 18 * px, view.y1 - 8 * px)}; };
        const std::string text = shortened(fp.reference, 16);
        if (!labels.add(names, at(part.y0 - 6 * px), size, text) && !labels.add(names, at(part.y1 + 20 * px), size, text) && always)
            labels.add(names, at(part.y0 - 6 * px), size, text, true);
    };
    const auto shown = [&](const KiCadPad& pad) {
        const auto it = shapes.find(&pad);
        if (it == shapes.end() || !pad.on_layer(layer) || pad.pad_number.empty()) return false;
        const Vec2 c = center(it->second.bbox);
        return c.x >= view.x0 && c.x <= view.x1 && c.y >= view.y0 && c.y <= view.y1;
    };
    if (target && shown(*target)) number(*target);
    for (const auto& fp : pcb.footprints)
        if (!f.reference.empty() && fp.reference == f.reference) name(fp, true);
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            if (&pad != target && shown(pad)) number(pad);
    for (const auto& fp : pcb.footprints)
        if (f.reference.empty() || fp.reference != f.reference) name(fp, false);
    if (hidden > 0) note = " " + std::to_string(hidden) + (hidden == 1 ? " pad number does" : " pad numbers do") + " not fit in the picture.";
    o += "<g class=\"numbers\" text-anchor=\"middle\" fill=\"#ffffff\" stroke=\"#1f2933\" paint-order=\"stroke\" stroke-width=\"" +
         um(3 * px) + "\">\n" + numbers + "</g>\n<g class=\"parts\" text-anchor=\"middle\" font-weight=\"bold\" fill=\"#1f2933\" "
         "stroke=\"#ffffff\" paint-order=\"stroke\" stroke-width=\"" + um(4 * px) + "\">\n" + names + "</g>\n";
    if (f.end_um)
        o += "<g id=\"span\" stroke=\"#d5001c\" stroke-dasharray=\"" + um(8 * px) + " " + um(6 * px) + "\">\n" +
             line(*f.position_um, *f.end_um, 3 * px) + "</g>\n" + mark(*f.end_um, 6 * px, 3 * px, "end-mark");
    // The circle goes around the pad if the finding is about the centre of the pad.
    double radius = 22 * px;
    if (target_here && norm(target->position_um - *f.position_um) < 1.0) {
        const Box& box = shapes.at(target).bbox;
        radius = std::max(radius, 0.5 * std::hypot(width(box), height(box)) + 6 * px);
    }
    return o + mark(*f.position_um, std::min(radius, 200 * px), 4 * px, "mark") + "</svg>\n";
}

}  // namespace

std::string render_finding_page_svg(const KiCadPcb& pcb, const FindingOrder& order, FindingNumber number,
                                    std::string_view board_name) {
    const FindingRecord* found = find_finding(order, number);
    if (!found) throw std::invalid_argument("The report has no finding with this number.");
    const FindingRecord& f = *found;
    const JoinedFinding& row = order.rows[static_cast<std::size_t>(number.number) - 1];
    const FindingGroup group = finding_group(f.code);

    std::string picture;
    int y = kPanelTop;
    std::string shown;
    if (f.position_um) {
        const KiCadPad* target = finding_pad(pcb, f);
        const std::string layer = copper_layer(pcb, f, target);
        const auto shapes = detail::exact_pad_geometry(pcb);
        std::vector<Box> skipped;
        const auto edges = detail::board_edges(pcb, skipped, 5.0);

        Box board;
        for (const auto& e : edges) {
            board.add(e.a);
            board.add(e.b);
            if (e.mid) board.add(*e.mid);
        }
        if (board.empty())
            for (const auto& [pad, geometry] : shapes) board.add(geometry.bbox);
        board.add(*f.position_um);
        const Panel left{kMargin, square(center(board), std::max({width(board), height(board), 1000.0}) * 0.53)};

        Vec2 centre = *f.position_um;
        double half = 2500.0;
        if (f.end_um) {
            centre = (*f.position_um + *f.end_um) * 0.5;
            half = std::max(half, norm(*f.end_um - *f.position_um) * 0.75);
        }
        if (target) half = std::max(half, std::min(std::max(target->size_um.x, target->size_um.y) * 1.5, 25000.0));
        const Panel right{kWidth - kMargin - kPanel, square(centre, half)};

        std::string note;
        picture = words(kMargin, kPanelTop - 12, 16, "font-weight=\"bold\"", "The board") +
                  words(kWidth - kMargin - kPanel, kPanelTop - 12, 16, "font-weight=\"bold\"", "The copper near the finding, layer " + shortened(layer, 30)) +
                  board_panel(pcb, left, shapes, edges, layer, row, f, right.view) +
                  near_panel(pcb, right, shapes, edges, layer, f, target, note) + left.scale() + right.scale();
        for (const Panel& p : {left, right})
            picture += "<rect x=\"" + std::to_string(p.x) + "\" y=\"" + std::to_string(kPanelTop) + "\" width=\"" + std::to_string(kPanel) +
                       "\" height=\"" + std::to_string(kPanel) + "\" fill=\"none\" stroke=\"#9aa5b1\"/>\n";
        shown = "Red: the finding. Orange: the net of the finding. Blue: other copper of the layer. The view is from the front of the board";
        shown += layer == "F.Cu" ? "." : ", through the board.";
        shown += note;
        if (!skipped.empty()) shown += " The page does not show " + std::to_string(skipped.size()) + " board edges that the program cannot read.";
        y += kPanel + 60;
    } else {
        picture = "<rect id=\"no-position\" x=\"" + std::to_string(kMargin) + "\" y=\"" + std::to_string(kPanelTop) + "\" width=\"" +
                  std::to_string(kWidth - 2 * kMargin) + "\" height=\"90\" fill=\"#eef2f6\" stroke=\"#9aa5b1\"/>\n" +
                  words(kMargin + 20, kPanelTop + 52, 18, "", "This finding has no position on the board, so the page has no picture.");
        y += 130;
    }

    std::vector<std::pair<std::string, std::string>> facts = {{"Finding", f.message.empty() ? "The check gives no text." : f.message}};
    facts.emplace_back("Measured", f.measured ? finding_value(*f.measured, f.units) : "The check gives no measured value.");
    facts.emplace_back("Limit", f.limit ? finding_value(*f.limit, f.units) + " (" + f.limit_kind + ")" : "The check gives no limit.");
    facts.emplace_back("Check", f.check);
    facts.emplace_back("Code", f.code);
    facts.emplace_back("Help", "docs/troubleshooting/" + std::string(finding_symptom(f.code)) + ".md");
    facts.emplace_back("Severity", f.severity.empty() ? "The check gives no severity." : f.severity);
    if (!f.net.empty()) facts.emplace_back("Net", f.net);
    if (!f.layer.empty()) facts.emplace_back("Layer", f.layer);
    if (!f.other.empty()) facts.emplace_back("Other object", f.other);
    if (f.position_um)
        facts.emplace_back("Position", "x " + finding_value(f.position_um->x / 1000.0, "mm") + ", y " + finding_value(f.position_um->y / 1000.0, "mm"));
    if (row.findings.size() > 1)
        facts.emplace_back("Joined", "This is finding " + std::to_string(number.member) + " of " + std::to_string(row.findings.size()) +
                                         " with this code on this object. Small red points show the others on the board.");

    std::string table;
    if (!shown.empty()) {
        table += words(kMargin, y, 14, "fill=\"#52606d\"", shown);
        y += 34;
    }
    for (const auto& [name, value] : facts) {
        table += words(kMargin, y, 16, "font-weight=\"bold\"", name);
        for (const auto& text : wrap(shortened(value, kMaxChars), kLineChars)) {
            table += words(kMargin + 130, y, 16, "", text);
            y += 23;
        }
        y += 5;
    }

    const int page_height = y + 10;
    const std::string id = std::to_string(number.number) + (number.member > 1 ? "." + std::to_string(number.member) : "");
    const std::string size = std::to_string(kWidth) + "\" height=\"" + std::to_string(page_height);
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + size + "\" viewBox=\"0 0 " + std::to_string(kWidth) + " " +
           std::to_string(page_height) + "\" font-family=\"sans-serif\" fill=\"#1f2933\">\n<title>" +
           finding_text("Finding " + id + ": " + shortened(f.object, 60)) + "</title>\n<rect width=\"" + size + "\" fill=\"#ffffff\"/>\n" +
           "<rect width=\"" + std::to_string(kWidth) + "\" height=\"10\" fill=\"" + group_colour(group) + "\"/>\n" +
           words(kMargin, 52, 26, "font-weight=\"bold\"", shortened(f.object, 60)) +
           words(kMargin, 84, 18, "font-weight=\"bold\" fill=\"" + std::string(group_colour(group)) + "\"", finding_group_title(group)) +
           words(kWidth - kMargin, 52, 16, "text-anchor=\"end\"", "Finding " + id + " of " + std::to_string(order.rows.size())) +
           words(kWidth - kMargin, 80, 16, "text-anchor=\"end\"", "Board: " + shortened(board_name, 60)) + picture + table + "</svg>\n";
}

}  // namespace kr
