// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_polygon_editor.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using exact::Point;
using Ring = ZonePolygon::Ring;

void check(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

void check_point(Point p) {
    check(std::in_range<std::int32_t>(p.x) && std::in_range<std::int32_t>(p.y),
          "The point is outside the KiCad coordinate range.");
}

Point snap(Point a, Point b) {
    check_point(a);
    check_point(b);
    const auto dx = b.x - a.x, dy = b.y - a.y;
    const auto x = std::abs(dx), y = std::abs(dy);
    // Select the nearest of the eight directions. Round a half nm away from the start.
    constexpr double tangent = 0.41421356237309505;  // tan(22.5 degrees)
    if (y <= x * tangent) return {b.x, a.y};
    if (x <= y * tangent) return {a.x, b.y};
    const auto d = (x + y + 1) / 2;
    return {a.x + (dx < 0 ? -d : d), a.y + (dy < 0 ? -d : d)};
}

Ring& active(ZonePolygon& zone) {
    return zone.cutouts.empty() ? zone.outline : zone.cutouts.back();
}

void append(Ring& ring, Point cursor, bool free_angle) {
    const Point p = ring.empty() || free_angle ? cursor : snap(ring.back(), cursor);
    check_point(p);
    ring.push_back(p);
}

Point next(const Ring& ring, std::size_t i) {
    return ring[(i + 1) % ring.size()];
}

bool intersects(const Ring& a, const Ring& b) {
    for (std::size_t i = 0; i < a.size(); ++i) {
        for (std::size_t j = 0; j < b.size(); ++j) {
            if (&a == &b && (j <= i + 1 || (i == 0 && j == a.size() - 1))) continue;
            if (exact::crossing(a[i], next(a, i), b[j], next(b, j)) != exact::Crossing::Apart)
                return true;
        }
    }
    return false;
}

// The rings have no common point. Count crossings of the ray to the right of p.
bool inside(const Ring& ring, Point p) {
    bool odd = false;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const auto a = ring[i], b = next(ring, i);
        if ((a.y > p.y) != (b.y > p.y) && (exact::orientation(a, b, p) > 0) == (b.y > a.y))
            odd = !odd;
    }
    return odd;
}

void validate_ring(const Ring& ring) {
    check(ring.size() >= 3, "A ring needs at least three points.");
    for (std::size_t i = 0; i < ring.size(); ++i) {
        check_point(ring[i]);
        check(exact::orientation(ring[i], next(ring, i), next(ring, i + 1)) != 0,
              "Remove duplicate or collinear points.");
    }
    // A simple ring with a nonzero turn has positive enclosed area.
    check(!intersects(ring, ring), "The ring intersects itself.");
}

void validate(const ZonePolygon& zone) {
    validate_ring(zone.outline);
    for (std::size_t i = 0; i < zone.cutouts.size(); ++i) {
        const auto& hole = zone.cutouts[i];
        validate_ring(hole);
        check(!intersects(zone.outline, hole) && inside(zone.outline, hole.front()),
              "Keep the cutout inside the outline.");
        for (std::size_t j = 0; j < i; ++j) {
            const auto& other = zone.cutouts[j];
            check(!intersects(other, hole) && !inside(other, hole.front()) && !inside(hole, other.front()),
                  "Keep the cutouts apart.");
        }
    }
}

int nm(double um) {
    const double n = std::round(um * 1000);
    check(n >= std::numeric_limits<int>::min() && n <= std::numeric_limits<int>::max(),
          "The value is outside the KiCad range.");
    return static_cast<int>(n);
}

ZonePolygon load(const KiCadZone& zone) {
    ZonePolygon draft;
    draft.net = zone.net_name;
    draft.layers = zone.layers;
    draft.priority = zone.priority;
    draft.clearance = nm(zone.clearance_um);
    draft.thermal_gap = nm(zone.thermal_gap_um);
    draft.thermal_bridge_width = nm(zone.thermal_bridge_width_um);
    draft.connect_pads = zone.connect_pads_mode;
    auto points = [](const std::vector<Vec2>& vertices) {
        Ring ring;
        for (auto v : vertices) ring.push_back({nm(v.x), nm(v.y)});
        return ring;
    };
    draft.outline = points(zone.outline_um);
    for (const auto& hole : zone.cutouts_um) draft.cutouts.push_back(points(hole));
    return draft;
}

KiCadZone make_zone(const KiCadPcb& board, const ZonePolygon& draft) {
    const auto* net = board.find_net(draft.net);
    check(net && !draft.net.empty(), "Select a board net.");
    const auto copper = board.copper_layer_names();
    check(!draft.layers.empty(), "Select a copper layer.");
    for (const auto& layer : draft.layers) {
        check(std::find(copper.begin(), copper.end(), layer) != copper.end() &&
                  std::count(draft.layers.begin(), draft.layers.end(), layer) == 1,
              "Select each copper layer only once.");
    }
    check(draft.priority >= 0 && draft.clearance >= 0 && draft.thermal_gap >= 0 &&
              draft.thermal_bridge_width >= 10000, "Check the zone rules.");
    const auto& mode = draft.connect_pads;
    check(mode == "thermal" || mode == "yes" || mode == "no" || mode == "thru_hole_only",
          "Select a pad connection mode.");
    KiCadZone zone;
    zone.net_name = net->name;
    zone.net_id = net->id;
    zone.layers = draft.layers;
    zone.priority = draft.priority;
    zone.clearance_um = draft.clearance / 1000.0;
    zone.thermal_gap_um = draft.thermal_gap / 1000.0;
    zone.thermal_bridge_width_um = draft.thermal_bridge_width / 1000.0;
    zone.connect_pads_mode = mode;
    auto vertices = [](const Ring& ring) {
        std::vector<Vec2> result;
        for (auto p : ring) result.push_back({p.x / 1000.0, p.y / 1000.0});
        return result;
    };
    zone.outline_um = vertices(draft.outline);
    for (const auto& hole : draft.cutouts) zone.cutouts_um.push_back(vertices(hole));
    return zone;
}

// Keep the old UUID, name, hatch, thickness and other settings outside this editor.
// Remove the fill flag and all copper that came from the old fill.
std::string replacement(const KiCadPcb& board, const KiCadZone& old, const KiCadZone& zone) {
    const auto& original = board.root.items.at(old.top_level_index);
    const auto text = format_kicad_zone(zone, 0, board.uses_named_nets, zone.net_id, board.indent, board.newline);
    const auto saved = parse_kicad_sexpr(text);
    auto edited = [](const std::string& key) {
        return key == "net" || key == "net_name" || key == "layer" || key == "layers" ||
               key == "priority" || key == "connect_pads" || key == "polygon" || key == "fill";
    };
    auto thermal = [](const std::string& key) {
        return key == "thermal_gap" || key == "thermal_bridge_width";
    };
    const auto prefix = board.newline + board.indent + board.indent;
    std::string result = "(zone";
    for (const auto& node : saved.items) {
        if (!node.is_list || !edited(node.head())) continue;
        if (node.head() != "fill") {
            result += prefix + text.substr(node.byte_start, node.byte_end - node.byte_start);
            continue;
        }
        result += prefix + "(fill";
        for (const auto& rule : node.items) {
            if (rule.is_list && thermal(rule.head()))
                result += " " + text.substr(rule.byte_start, rule.byte_end - rule.byte_start);
        }
        if (const auto* fill = original.find("fill")) {
            for (const auto& rule : fill->items) {
                if (rule.is_list && !thermal(rule.head()))
                    result += " " + board.raw_text.substr(rule.byte_start, rule.byte_end - rule.byte_start);
            }
        }
        result += ")";
    }
    for (const auto& node : original.items) {
        if (node.is_list && !edited(node.head()) && node.head() != "filled_polygon" && node.head() != "fill_segments")
            result += prefix + board.raw_text.substr(node.byte_start, node.byte_end - node.byte_start);
    }
    return result + board.newline + board.indent + ")";
}
}  // namespace

ZonePolygonEditor::ZonePolygonEditor(const KiCadPcb& board, std::optional<std::size_t> index)
    : source_(board.raw_text), index_(index), draft_(std::in_place), drawing_(!index) {
    if (!index) return;
    const auto& old = board.zones.at(*index);
    check(!old.is_keepout, "Select a copper zone.");
    const auto& node = board.root.items.at(old.top_level_index);
    for (const auto* polygon : node.find_all("polygon")) {
        const auto* pts = polygon->find("pts");
        check(pts && !pts->find("arc"), "Select a polygon with straight edges.");
    }
    draft_ = load(old);
}

ZonePolygon& ZonePolygonEditor::draft() { return draft_.value(); }

void ZonePolygonEditor::start_cutout() {
    check(!drawing_, "Finish the current ring first.");
    draft().cutouts.emplace_back();
    drawing_ = true;
}

void ZonePolygonEditor::add_vertex(Point cursor, bool free_angle) {
    check(drawing_, "Start a ring first.");
    append(active(draft()), cursor, free_angle);
}

ZonePolygon ZonePolygonEditor::preview(bool free_angle, std::optional<Point> cursor) const {
    auto result = draft_.value();
    if (!drawing_) return result;
    auto& ring = active(result);
    if (cursor) append(ring, *cursor, free_angle);
    if (!free_angle && ring.size() >= 3) {
        const auto a = ring.back(), b = ring.front();
        check_point(a);
        check_point(b);
        const auto dx = b.x - a.x, dy = b.y - a.y;
        const auto d = std::min(std::abs(dx), std::abs(dy));
        if (d && std::abs(dx) != std::abs(dy)) {
            // Close with a diagonal and an axial edge. Reverse their order to avoid a flat corner.
            const Point step{dx < 0 ? -d : d, dy < 0 ? -d : d};
            Point bend{a.x + step.x, a.y + step.y};
            if (!exact::orientation(ring[ring.size() - 2], a, bend) || !exact::orientation(bend, b, ring[1]))
                bend = {b.x - step.x, b.y - step.y};
            ring.push_back(bend);
        }
    }
    return result;
}

void ZonePolygonEditor::finish_ring(bool free_angle) {
    check(drawing_, "Start a ring first.");
    auto closed = preview(free_angle);
    validate(closed);
    draft_ = std::move(closed);
    drawing_ = false;
}

void ZonePolygonEditor::cancel() {
    draft_.reset();
    drawing_ = false;
}

ZonePolygonCommand ZonePolygonEditor::commit() {
    check(!drawing_, "Finish the current ring first.");
    validate(draft());
    const auto board = read_kicad_pcb(source_);
    auto zone = make_zone(board, draft());
    KiCadEditSet edits;
    if (index_) {
        const auto& old = board.zones.at(*index_);
        edits.replace_top_level_raw.emplace_back(old.top_level_index, replacement(board, old, zone));
    } else {
        std::size_t id = board.zones.size();
        do {
            zone.uuid = deterministic_zone_uuid(zone.net_name, zone.layers.front(), id++);
        } while (std::any_of(board.zones.begin(), board.zones.end(),
                             [&](const auto& other) { return other.uuid == zone.uuid; }));
        edits.add_zones.push_back(zone);
    }
    ZonePolygonCommand command;
    command.after_ = board.write_with_edits(edits);
    const auto saved = read_kicad_pcb(command.after_);
    const auto& changed = saved.zones.at(index_.value_or(board.zones.size()));
    check(load(changed) == draft() && changed.filled_polygons.empty(), "The saved zone differs from the preview.");
    command.before_ = std::move(source_);
    cancel();
    return command;
}

void ZonePolygonCommand::undo(std::string& board) const {
    check(board == after_, "The board changed after the zone edit.");
    board = before_;
}

void ZonePolygonCommand::redo(std::string& board) const {
    check(board == before_, "The board changed before the zone edit.");
    board = after_;
}
}  // namespace kr
