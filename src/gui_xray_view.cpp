// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_xray_view.hpp"

#include "board_shapes.hpp"
#include "gui_runner.hpp"
#include "kr/kicad_pcb.hpp"
#include "native_records.hpp"
#include "kr/gui_quick_view.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {

// Sweep between successive vertex heights. Pair crossings by parity, including
// the two opposite edges KiCad uses to bridge a hole. Keep an unchanged pair
// open across rows so a vertex elsewhere does not split a long trapezoid.
std::vector<XrayTriangle> xray_triangulate(const std::vector<Vec2>& points) {
    struct Edge {
        Vec2 a, b;
        double x(double y) const { return a.x + (b.x - a.x) * ((y - a.y) / (b.y - a.y)); }
    };
    std::vector<Edge> edges;
    std::vector<double> rows;
    if (points.size() < 3) return {};
    Vec2 prev = points.back();
    for (Vec2 pt : points) {
        if (!std::isfinite(pt.x) || !std::isfinite(pt.y)) return {};
        if (pt.y != prev.y) edges.push_back(pt.y < prev.y ? Edge{pt, prev} : Edge{prev, pt});
        rows.push_back(pt.y);
        prev = pt;
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    std::stable_sort(edges.begin(), edges.end(), [](auto a, auto b) { return a.a.y < b.a.y; });
    std::vector<XrayTriangle> triangles;
    std::vector<std::size_t> active;
    struct Span { std::size_t left, right; double start; };
    std::vector<Span> spans, next;
    std::vector<std::size_t> slot(edges.size());
    std::size_t cursor = 0;
    for (std::size_t row = 0; row < rows.size(); ++row) {
        const double y = rows[row];
        std::erase_if(active, [&](auto i) { return edges[i].b.y <= y; });
        while (cursor < edges.size() && edges[cursor].a.y == y) active.push_back(cursor++);
        if (active.size() % 2 != 0) return {};
        const double mid = row + 1 == rows.size() ? y : (rows[row + 1] + y) * 0.5;
        std::sort(active.begin(), active.end(), [&](auto i, auto j) {
            const double a = edges[i].x(mid), b = edges[j].x(mid);
            return a == b ? i < j : a < b;
        });
        next.clear();
        for (std::size_t i = 0; i < active.size(); i += 2) {
            slot[active[i]] = next.size();
            next.push_back({active[i], active[i + 1], y});
        }
        // Each edge belongs to at most one span on either side of this row.
        for (const Span& s : spans) {
            const auto idx = slot[s.left];
            if (idx < next.size() && next[idx].left == s.left && next[idx].right == s.right) {
                next[idx].start = s.start;
                continue;
            }
            const auto& l = edges[s.left];
            const auto& r = edges[s.right];
            const Vec2 a{l.x(s.start), s.start}, b{r.x(s.start), s.start};
            const Vec2 c{r.x(y), y}, d{l.x(y), y};
            if (b.x > a.x) triangles.push_back({a, b, c});
            if (c.x > d.x) triangles.push_back({a, c, d});
        }
        spans.swap(next);
    }
    return triangles;
}

namespace {

Shape pad_shape(const KiCadPad& pad, const KiCadSExpr* node) {
    if (pad.pad_shape == "trapezoid") return detail::trapezoid_pad_shape(pad, node);
    if (pad.pad_shape != "roundrect") return pad.copper_shape_world();
    const double hx = pad.size_um.x / 2, hy = pad.size_um.y / 2;
    const double r = std::min(hx, hy) * std::clamp(2 * pad.roundrect_rratio.value_or(0.25), 0.0, 1.0);
    if (r == 0) return pad.copper_shape_world();
    std::vector<Vec2> contour;
    for (int i = 0; i < 4; ++i) {
        const Vec2 center{(i == 0 || i == 3) ? hx - r : r - hx, i < 2 ? hy - r : r - hy};
        for (int j = 0; j <= 8; ++j) {
            const Vec2 p = center + rotate({r, 0}, 90.0 * i + 11.25 * j);
            contour.push_back(pad.position_um + rotate(p + pad.drill_offset_um, -pad.rotation_deg));
        }
    }
    return Shape::polygon(std::move(contour));
}

}  // namespace

bool XrayBoard::load_text(std::string_view text, std::string& error) {
    *this = {};
    error.clear();
    try {
        const auto pcb = gui_preview_board(text);
        auto names = pcb.copper_layer_names();
        if (names.empty()) names = {"F.Cu", "B.Cu"};
        for (const auto& name : names) layers.push_back({name, {}});
        for (const auto& n : pcb.nets) if (!n.name.empty()) nets.insert(n.name);

        auto add = [&](const std::string& name, XrayKind kind, const std::string& net, Shape shape) {
            auto layer = std::find_if(layers.begin(), layers.end(), [&](const auto& l) { return l.name == name; });
            if (layer == layers.end()) return;
            XrayCopper item{kind, net, std::move(shape), {}};
            if (kind == XrayKind::Pour) {
                item.triangles = xray_triangulate(item.shape.pts);
                if (item.triangles.empty()) return;
            }
            bounds.add(item.shape.bbox());
            layer->copper.push_back(std::move(item));
        };
        for (const auto& zone : pcb.zones)
            for (const auto& fill : zone.filled_polygons)
                add(fill.layer, XrayKind::Pour, fill.net_name, Shape::polygon(fill.pts_um));

        auto track = [&](const KiCadSegment& s) {
            if (!(s.width_um > 0)) throw std::invalid_argument("Invalid copper width");
            add(s.layer, XrayKind::Track, s.net_name, Shape::capsule(s.start_um, s.end_um, s.width_um / 2));
        };
        for (const auto& s : pcb.segments) {
            const auto& node = pcb.root.items.at(s.top_level_index);
            const auto* start = node.find("start");
            const auto* end = node.find("end");
            if (!start || !end || start->size() < 3 || end->size() < 3 || s.layer.empty())
                throw std::invalid_argument("Incomplete copper segment");
            track(s);
        }
        for (const auto& arc : pcb.arcs)
            for (const auto& chord : arc.chords(false)) track(chord);

        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            for (const auto* rect : node.find_all("fp_rect")) {
                const auto* layer = rect->find("layer");
                if (!layer || !detail::on_copper_layer(*rect)) continue;
                std::vector<Shape> shapes;
                if (detail::copper_graphic_shapes(*rect, &fp, shapes))
                    for (auto& shape : shapes)
                        add(layer->atom_at(1), XrayKind::Pad, {}, std::move(shape));
            }
            const auto nodes = node.find_all("pad");
            if (nodes.size() != fp.pads.size()) throw std::invalid_argument("Incomplete pad");
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& pad = fp.pads[i];
                if (pad.pad_type == "np_thru_hole") continue;
                if (!(pad.size_um.x > 0 && pad.size_um.y > 0)) throw std::invalid_argument("Invalid pad size");
                Shape shape = pad_shape(pad, nodes[i]);
                if (auto hole = pad.hole_shape_world()) shape.holes.push_back(std::move(*hole));
                for (const auto& name : pad.copper_layers) add(name, XrayKind::Pad, pad.net_name, shape);
            }
        }
        for (const auto& via : pcb.vias) {
            const auto* at = pcb.root.items.at(via.top_level_index).find("at");
            if (!at || at->size() < 3 || !(via.size_um > 0) || via.span_layers.empty())
                throw std::invalid_argument("Incomplete copper via");
            XrayCopper item{XrayKind::Via, via.net_name, Shape::circle(via.position_um, via.size_um / 2), {}};
            bounds.add(item.shape.bbox());
            vias.push_back({std::move(item), via.span_layers});
        }
        return true;
    } catch (const std::exception& ex) {
        *this = {};
        error = std::string("Cannot load X-Ray board: ") + ex.what();
        return false;
    }
}

bool XrayBoard::load_file(const std::string& path, std::string& error) {
    try {
        return load_text(detail::read_native_bytes(gui_path(path)), error);
    } catch (const std::exception& e) {
        *this = {};
        error = "Cannot read X-Ray board '" + path + "': " + e.what();
        return false;
    }
}

std::string xray_sibling(std::string net) {
    if (net.ends_with("_P")) net.back() = 'N';
    else if (net.ends_with("_N")) net.back() = 'P';
    else if (net.ends_with('+')) net.back() = '-';
    else if (net.ends_with('-')) net.back() = '+';
    else return {};
    return net;
}

bool XrayView::load_comparison(const std::string& path, std::string& error) {
    compare = after.load_file(path, error);
    needs_fit = true;
    return compare;
}

std::set<std::string> XrayView::nets() const {
    auto result = before.nets;
    if (compare) result.insert(after.nets.begin(), after.nets.end());
    return result;
}

bool XrayView::spotlight(const std::string& name, bool pair) {
    auto known = [&](const auto& n) { return before.nets.contains(n) || (compare && after.nets.contains(n)); };
    if (!name.empty() && !known(name)) return false;
    auto other = pair ? xray_sibling(name) : std::string{};
    if (pair && !known(other)) return false;
    net = name;
    sibling = std::move(other);
    return true;
}

void XrayView::set_opacity(int percent) {
    (net.empty() ? all_opacity : context_opacity) = std::clamp(percent, 10, 85);
}

void XrayView::fit(float pane_width, float pane_height) {
    Box b = before.bounds;
    if (compare) b.add(after.bounds);
    if (b.empty()) b = {0, 0, 100000, 80000};
    GuiQuickBoardScene scene;
    scene.min_x_mm = b.x0 / 1000;
    scene.min_y_mm = b.y0 / 1000;
    scene.max_x_mm = b.x1 / 1000;
    scene.max_y_mm = b.y1 / 1000;
    camera.fit(scene, pane_width, pane_height, 0.045f);
    needs_fit = false;
}

std::vector<XrayDraw> XrayView::composite(const XrayBoard& board) const {
    std::vector<XrayDraw> result, focus;
    auto add = [&](const XrayCopper& item, const std::string& layer) {
        const bool selected = !item.net.empty() && (item.net == net || item.net == sibling);
        const float factor = item.kind == XrayKind::Pour ? 0.20f : 1.0f;
        const float alpha = selected ? 1.0f : factor * static_cast<float>(opacity()) / 100.0f;
        (selected ? focus : result).push_back({&item, &layer, selected, alpha});
    };
    for (auto i = board.layers.rbegin(); i != board.layers.rend(); ++i)
        if (!hidden.contains(i->name))
            for (const auto& item : i->copper) add(item, i->name);
    auto flush = [&] {
        result.insert(result.end(), focus.begin(), focus.end());
        focus.clear();
    };
    flush();
    for (const auto& via : board.vias) {
        for (const auto& layer : via.span) {
            if (hidden.contains(layer)) continue;
            add(via.item, layer);
            break;
        }
    }
    flush();
    return result;
}

std::string XrayView::pick(const XrayBoard& board, Vec2 point_um, double tolerance_um) const {
    const auto order = composite(board);
    double best = tolerance_um;
    std::string found;
    for (auto i = order.rbegin(); i != order.rend(); ++i) {
        const auto& item = *i->item;
        if (item.net.empty() || item.kind == XrayKind::Pour) continue;
        if (!item.shape.holes.empty() && point_in_shape(point_um, item.shape.holes.front())) return item.net;
        const double distance = dist_point_shape(point_um, item.shape);
        if (distance <= 0) return item.net;
        if (distance < best) {
            best = distance;
            found = item.net;
        }
    }
    return found;
}

}  // namespace kr
