// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/movable_fills.hpp"

#include "kr/diff_pair_router.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace kr {

namespace {

constexpr double kLocalStepUm = 50.0;
constexpr double kWholeStepUm = 100.0;
constexpr double kMaxCells = 4e6;
constexpr double kWindowUm = 1000.0;

Box path_box(const std::vector<Vec2>& path, double radius) {
    Box box;
    for (const Vec2 p : path) box.add(p);
    return box.inflated(radius);
}

// The box of the path along the line from its first to its last point.
struct TurnedBox {
    Vec2 origin, along;
    Box box;  // x is the distance along the line, and y the distance from it

    TurnedBox(const std::vector<Vec2>& path, double radius) : origin(path.front()), along(path.back() - path.front()) {
        const double length = norm(along);
        along = length > 0.0 ? along * (1.0 / length) : Vec2{1.0, 0.0};
        for (const Vec2 p : path) box.add(turned(p));
        box = box.inflated(radius);
    }
    Vec2 turned(Vec2 p) const {
        const Vec2 d = p - origin;
        return {dot(d, along), along.x * d.y - along.y * d.x};
    }
    bool contains(Vec2 p) const { return box.contains(turned(p)); }
};

bool apart(const Box& a, const Box& b) {
    return a.x1 < b.x0 || a.x0 > b.x1 || a.y1 < b.y0 || a.y0 > b.y1;
}

// Give each group of cells with `on` that touch at their sides one number from 1.
template <class On>
std::vector<int> label_cells(int nx, int ny, On on) {
    std::vector<int> label(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny), 0);
    std::vector<int> stack;
    int count = 0;
    for (int start = 0; start < nx * ny; ++start) {
        if (label[static_cast<std::size_t>(start)] || !on(start)) continue;
        label[static_cast<std::size_t>(start)] = ++count;
        stack.push_back(start);
        while (!stack.empty()) {
            const int c = stack.back(), x = c % nx;
            stack.pop_back();
            const int next[4] = {x > 0 ? c - 1 : -1, x + 1 < nx ? c + 1 : -1, c - nx, c + nx};
            for (const int n : next) {
                if (n < 0 || n >= nx * ny || label[static_cast<std::size_t>(n)] || !on(n)) continue;
                label[static_cast<std::size_t>(n)] = count;
                stack.push_back(n);
            }
        }
    }
    return label;
}

}  // namespace

bool MovableFills::moves(const KiCadPcb& pcb, const KiCadZone& zone) {
    if (zone.is_keepout || zone_fill_is_fixed(pcb, zone)) return false;
    if (zone.top_level_index >= pcb.root.items.size()) return true;
    const auto& node = pcb.root.items[zone.top_level_index];
    for (const auto& item : node.items) {
        if (!item.is_list && !item.quoted && item.atom == "locked") return false;
    }
    const auto* locked = node.find("locked");
    return !locked || (locked->size() >= 2 && !locked->items[1].is_list && locked->items[1].atom == "no");
}

MovableFills::MovableFills(const KiCadPcb& pcb) {
    std::vector<Fill> fills;
    for (const auto& zone : pcb.zones) {
        if (!moves(pcb, zone)) continue;
        for (const auto& poly : zone.filled_polygons) {
            if (poly.pts_um.size() < 3) continue;
            Fill fill{poly.layer, poly.net_name, poly.pts_um, poly.bbox_um, zone.clearance_um, zone.min_thickness_um, {}};
            const Box near = fill.bbox.inflated(fill.min_width);
            for (const auto& fp : pcb.footprints) {
                for (const auto& pad : fp.pads) {
                    if (pad.net_name != fill.net || !pad.on_layer(fill.layer)) continue;
                    Shape shape = pad.copper_shape_world();
                    if (!apart(shape.bbox(), near)) fill.joined.push_back(std::move(shape));
                }
            }
            for (const auto& via : pcb.vias) {
                if (via.net_name != fill.net || !via.spans_layer(fill.layer)) continue;
                Shape shape = Shape::circle(via.position_um, via.size_um * 0.5);
                if (!apart(shape.bbox(), near)) fill.joined.push_back(std::move(shape));
            }
            fills.push_back(std::move(fill));
        }
    }
    fills_ = std::make_shared<const std::vector<Fill>>(std::move(fills));
    if (fills_->empty()) return;
    // The copper of the board also counts, because a saved fill can be older than a track.
    for (const auto& seg : pcb.segments) add_copper(seg.layer, seg.start_um, seg.end_um, seg.width_um * 0.5, seg.net_name, 0.0);
    for (const auto& arc : pcb.arcs) {
        for (const auto& c : arc.chords(true)) add_copper(c.layer, c.start_um, c.end_um, c.width_um * 0.5, c.net_name, 0.0);
    }
    std::set<std::string> layers;
    for (const auto& fill : *fills_) layers.insert(fill.layer);
    for (const auto& via : pcb.vias) {
        for (const auto& layer : layers) {
            if (via.spans_layer(layer)) {
                add_copper(layer, via.position_um, via.position_um, via.size_um * 0.5, via.net_name, 0.0);
            }
        }
    }
}

int MovableFills::Grid::at(Vec2 p) const {
    const int x = static_cast<int>(std::floor((p.x - box.x0) / step));
    const int y = static_cast<int>(std::floor((p.y - box.y0) / step));
    return x < 0 || y < 0 || x >= nx || y >= ny ? -1 : y * nx + x;
}

void MovableFills::block(Grid& grid, Vec2 a, Vec2 b, double radius) {
    Box box;
    box.add(a);
    box.add(b);
    box = box.inflated(radius);
    const int x0 = std::max(0, static_cast<int>(std::floor((box.x0 - grid.box.x0) / grid.step)));
    const int y0 = std::max(0, static_cast<int>(std::floor((box.y0 - grid.box.y0) / grid.step)));
    const int x1 = std::min(grid.nx - 1, static_cast<int>(std::floor((box.x1 - grid.box.x0) / grid.step)));
    const int y1 = std::min(grid.ny - 1, static_cast<int>(std::floor((box.y1 - grid.box.y0) / grid.step)));
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            if (dist_point_segment(grid.centre(x, y), a, b) < radius) {
                grid.cells[static_cast<std::size_t>(y * grid.nx + x)] = 0;
            }
        }
    }
}

MovableFills::Grid MovableFills::make_grid(const Fill& fill, const Box& box, double min_step) const {
    Grid grid;
    grid.box = box;
    const double w = box.x1 - box.x0, h = box.y1 - box.y0;
    grid.step = std::max(min_step, std::sqrt(w * h / kMaxCells));
    grid.nx = std::max(1, static_cast<int>(std::ceil(w / grid.step)));
    grid.ny = std::max(1, static_cast<int>(std::ceil(h / grid.step)));
    const auto nx = static_cast<std::size_t>(grid.nx), ny = static_cast<std::size_t>(grid.ny);
    grid.cells.assign(nx * ny, 0);

    // KiCad writes a hole as a cut of zero width from the edge. The even-odd rule ignores such a cut.
    std::vector<std::vector<double>> crossings(ny);
    for (std::size_t i = 0; i < fill.pts.size(); ++i) {
        Vec2 a = fill.pts[i], b = fill.pts[(i + 1) % fill.pts.size()];
        if (a.y == b.y) continue;
        if (a.y > b.y) std::swap(a, b);
        const int first = std::max(0, static_cast<int>(std::ceil((a.y - box.y0) / grid.step - 0.5)));
        for (int y = first; y < grid.ny; ++y) {
            const double cy = grid.centre(0, y).y;
            if (cy >= b.y) break;
            if (cy < a.y) continue;
            crossings[static_cast<std::size_t>(y)].push_back(a.x + (b.x - a.x) * ((cy - a.y) / (b.y - a.y)));
        }
    }
    for (int y = 0; y < grid.ny; ++y) {
        auto& row = crossings[static_cast<std::size_t>(y)];
        std::sort(row.begin(), row.end());
        for (std::size_t i = 0; i + 1 < row.size(); i += 2) {
            for (int x = std::max(0, static_cast<int>(std::ceil((row[i] - box.x0) / grid.step - 0.5)));
                 x < grid.nx && grid.centre(x, y).x < row[i + 1]; ++x) {
                grid.cells[static_cast<std::size_t>(y * grid.nx + x)] = 1;
            }
        }
    }
    for (const Shape& shape : fill.joined) {
        const Box sb = shape.bbox();
        if (apart(sb, box)) continue;
        for (int y = std::max(0, static_cast<int>((sb.y0 - box.y0) / grid.step));
             y < grid.ny && grid.centre(0, y).y <= sb.y1; ++y) {
            for (int x = std::max(0, static_cast<int>((sb.x0 - box.x0) / grid.step));
                 x < grid.nx && grid.centre(x, y).x <= sb.x1; ++x) {
                if (point_in_shape(grid.centre(x, y), shape)) grid.cells[static_cast<std::size_t>(y * grid.nx + x)] = 2;
            }
        }
    }

    // Remove the cells that are nearer to a place without copper than half of the minimum width.
    const double reach = fill.min_width * 0.5 / grid.step;
    const int r = static_cast<int>(std::floor(reach));
    if (r > 0) {
        const std::vector<std::uint8_t> copper = grid.cells;
        for (int y = 0; y < grid.ny; ++y) {
            for (int x = 0; x < grid.nx; ++x) {
                const int c = y * grid.nx + x;
                if (copper[static_cast<std::size_t>(c)]) continue;
                const bool rim = (x > 0 && copper[static_cast<std::size_t>(c - 1)]) ||
                                 (x + 1 < grid.nx && copper[static_cast<std::size_t>(c + 1)]) ||
                                 (y > 0 && copper[static_cast<std::size_t>(c - grid.nx)]) ||
                                 (y + 1 < grid.ny && copper[static_cast<std::size_t>(c + grid.nx)]);
                if (!rim) continue;
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        const int px = x + dx, py = y + dy;
                        if (px < 0 || py < 0 || px >= grid.nx || py >= grid.ny || dx * dx + dy * dy > reach * reach) continue;
                        auto& cell = grid.cells[static_cast<std::size_t>(py * grid.nx + px)];
                        if (cell == 1) cell = 0;
                    }
                }
            }
        }
    }
    for (const Copper& c : copper_) {
        if (c.layer == fill.layer && c.net != fill.net) {
            block(grid, c.a, c.b, c.half_w + std::max(c.clearance, fill.clearance) + fill.min_width * 0.5);
        }
    }
    return grid;
}

void MovableFills::add_copper(std::string_view layer, Vec2 a, Vec2 b, double half_w, std::string_view net,
                              double clearance_um) {
    for (auto& [index, grid] : whole_) {
        const Fill& fill = (*fills_)[index];
        if (fill.layer == layer && fill.net != net) {
            auto own = std::make_shared<Grid>(*grid);
            block(*own, a, b, half_w + std::max(clearance_um, fill.clearance) + fill.min_width * 0.5);
            grid = std::move(own);
        }
    }
    copper_.push_back({std::string(layer), std::string(net), a, b, half_w, clearance_um});
}

std::vector<std::string> MovableFills::entered(std::string_view layer, const std::vector<Vec2>& path, double half_w,
                                               std::string_view net, double clearance_um) const {
    std::set<std::string> nets;
    for (const Fill& fill : *fills_) {
        const double reach = half_w + std::max(clearance_um, fill.clearance);
        if (fill.layer != layer || fill.net == net || nets.count(fill.net) || apart(path_box(path, reach), fill.bbox)) continue;
        const Shape shape = Shape::polygon(fill.pts);
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
            if (segment_closer_than(path[i], path[i + 1], shape, reach)) {
                nets.insert(fill.net);
                break;
            }
        }
    }
    return {nets.begin(), nets.end()};
}

std::string MovableFills::refill_note(std::string_view net) {
    return "The new copper enters the zone fill of net '" + std::string(net) + "'. Fill all zones again before you check DRC.";
}

std::string MovableFills::cut_by(std::string_view layer, const std::vector<Vec2>& path, double half_w,
                                 std::string_view net, double clearance_um) const {
    for (std::size_t i = 0; i < fills_->size(); ++i) {
        const Fill& fill = (*fills_)[i];
        if (fill.layer == layer && fill.net != net && cuts(i, path, half_w, clearance_um)) return fill.net;
    }
    return {};
}

bool MovableFills::cuts(std::size_t index, const std::vector<Vec2>& path, double half_w, double clearance_um) const {
    const Fill& fill = (*fills_)[index];
    const double radius = half_w + std::max(clearance_um, fill.clearance) + fill.min_width * 0.5;
    const Box near = path_box(path, radius + kWindowUm);
    if (path.size() < 2 || apart(path_box(path, radius), fill.bbox)) return false;
    const TurnedBox own(path, radius + kLocalStepUm);  // the pockets between the fingers are in this box
    // The grids need a rim without copper around the fill.
    const Box all = fill.bbox.inflated(2.0 * kWholeStepUm);

    // Compare the parts of the fill near the path before and after the path.
    const Box window{std::max(near.x0, all.x0), std::max(near.y0, all.y0), std::min(near.x1, all.x1),
                     std::min(near.y1, all.y1)};
    const Grid before = make_grid(fill, window, kLocalStepUm);
    Grid after = before;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) block(after, path[i], path[i + 1], radius);
    const auto old_part = label_cells(before.nx, before.ny, [&](int c) { return before.cells[static_cast<std::size_t>(c)] != 0; });
    const auto new_part = label_cells(after.nx, after.ny, [&](int c) { return after.cells[static_cast<std::size_t>(c)] != 0; });
    std::map<int, std::map<int, std::vector<Vec2>>> parts;  // old part, new part, its places
    for (int c = 0; c < after.nx * after.ny; ++c) {
        const auto k = static_cast<std::size_t>(c);
        if (!new_part[k]) continue;
        const Vec2 p = after.centre(c % after.nx, c / after.nx);
        if (after.cells[k] == 2 || !own.contains(p)) parts[old_part[k]][new_part[k]].push_back(p);
    }
    if (std::none_of(parts.begin(), parts.end(), [](const auto& old) { return old.second.size() > 1; })) return false;

    // The parts can still be one part of the full fill, on a way around the path.
    const auto [it, made] = whole_.try_emplace(index);
    if (made) it->second = std::make_shared<const Grid>(make_grid(fill, all, kWholeStepUm));
    Grid whole = *it->second;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) block(whole, path[i], path[i + 1], radius);
    const auto whole_part = label_cells(whole.nx, whole.ny, [&](int c) { return whole.cells[static_cast<std::size_t>(c)] != 0; });
    for (const auto& [old, pieces] : parts) {
        std::set<int> common;
        bool first = true;
        for (const auto& [piece, places] : pieces) {
            std::set<int> here;
            for (const Vec2 p : places) {
                const int c = whole.at(p);
                if (c >= 0 && whole_part[static_cast<std::size_t>(c)]) here.insert(whole_part[static_cast<std::size_t>(c)]);
            }
            if (first) {
                common = std::move(here);
            } else {
                std::erase_if(common, [&](int part) { return !here.count(part); });
            }
            first = false;
        }
        if (pieces.size() > 1 && common.empty()) return true;
    }
    return false;
}

}  // namespace kr
