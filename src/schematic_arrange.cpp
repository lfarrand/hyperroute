// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_arrange.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Node = KiCadSExpr;
using Selection = SchematicArrangement::Selection;
using Distance = std::int64_t;
constexpr Distance mm = 1000000;
constexpr Distance grid = 1270000;  // 50 mil

Distance units(double value) {
    if (!std::isfinite(value) || std::abs(value) > 10000)
        throw std::invalid_argument("Invalid schematic dimension.");
    return std::llround(value * mm);
}

struct Point {
    Distance x, y;
    bool operator==(const Point&) const = default;
    Point operator+(Point b) const { return {x + b.x, y + b.y}; }
    Point operator-(Point b) const { return {x - b.x, y - b.y}; }
};

struct Box {
    Point lo, hi;
    void include(Point p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    Box shifted(Point d) const { return {lo + d, hi + d}; }
    bool touches(Box b) const {
        return lo.x <= b.hi.x && lo.y <= b.hi.y && hi.x >= b.lo.x && hi.y >= b.lo.y;
    }
};

Box span(Point a, Point b) {
    Box result{a, a};
    result.include(b);
    return result;
}

const Node& child(const Node& n, std::string_view key) {
    if (auto* sub = n.find(key)) return *sub;
    throw std::invalid_argument("Missing schematic field " + std::string(key));
}

std::string field(const Node& n, std::string_view key) {
    auto* sub = n.find(key);
    return sub ? sub->atom_at(1) : "";
}

Point xy(const Node& n) { return {units(n.number_at(1)), units(n.number_at(2))}; }
Point at(const Node& n) { return xy(child(n, "at")); }

bool flag(const Node& n, std::string_view key) {
    auto* sub = n.find(key);
    return sub && (sub->size() == 1 || sub->atom_at(1) == "yes");
}

// Reserve the whole text envelope, including justification, rotated fields
// and the longest reference shown on any instance of a repeated sheet.
void include_text(Box& box, const Node& n, std::size_t letters) {
    const auto* effects = n.find("effects");
    if (!letters || flag(n, "hide") || (effects && flag(*effects, "hide"))) return;
    auto* font = effects ? effects->find("font") : nullptr;
    auto* justify = effects ? effects->find("justify") : nullptr;
    Point size = font && font->find("size") ? xy(*font->find("size")) : Point{grid, grid};
    size.x *= static_cast<Distance>(letters);
    auto offset = [&](Distance length, const char* first, const char* last) {
        if (justify) {
            for (const auto& token : justify->items) {
                if (token.atom == first) return Distance{0};
                if (token.atom == last) return length;
            }
        }
        return length / 2;
    };
    Point shift{offset(size.x, "left", "right"), offset(size.y, "top", "bottom")};
    const auto& pos = child(n, "at");
    if (pos.size() > 3 && std::fmod(std::abs(pos.number_at(3)), 180) == 90) {
        std::swap(size.x, size.y);
        shift = {shift.y, size.y - shift.x};
    }
    Point start = xy(pos) - shift;
    box.include(start - Point{mm / 2, mm / 2});
    box.include(start + size + Point{mm / 2, mm / 2});
}

void fields(Box& box, const Node& n) {
    for (auto* prop : n.find_all("property")) {
        auto width = prop->atom_at(2).size();
        if (prop->atom_at(1) == "Reference" && n.find("instances")) {
            for (auto* project : n.find("instances")->find_all("project"))
                for (auto* path : project->find_all("path"))
                    width = std::max(width, field(*path, "reference").size());
        }
        include_text(box, *prop, width);
    }
}

struct Part {
    const Node* node;
    Box bounds;
    std::vector<Point> pins;
    Point delta{};
};

Part read_part(const Node& n, const Node& lib) {
    const Point origin = at(n);
    const auto& pos = child(n, "at");
    const double angle = pos.size() > 3 ? pos.number_at(3) : 0;
    const auto mirror = field(n, "mirror");
    auto world = [&](Point p) {
        if (mirror == "x") p.y = -p.y;
        if (mirror == "y") p.x = -p.x;
        if (angle == 90) return origin + Point{-p.y, -p.x};
        if (angle == 180) return origin + Point{-p.x, p.y};
        if (angle == 270) return origin + Point{p.y, p.x};
        if (angle != 0) throw std::invalid_argument("Unsupported symbol rotation.");
        return origin + Point{p.x, -p.y};
    };

    Part part{&n, {origin, origin}, {}};
    fields(part.bounds, n);
    // Take the union of library units. A shared file can show different
    // units in different instances. Extra contacts can only restrict a move.
    for (auto* unit : lib.find_all("symbol")) {
        for (const auto& shape : unit->items) {
            if (!shape.is_list) continue;
            if (shape.head() == "pin") part.pins.push_back(world(at(shape)));
            for (auto key : {"at", "start", "end", "mid", "center"})
                if (auto* p = shape.find(key)) part.bounds.include(world(xy(*p)));
            if (auto* pts = shape.find("pts"))
                for (auto* p : pts->find_all("xy")) part.bounds.include(world(xy(*p)));
            if (shape.head() == "circle") {
                const auto r = units(child(shape, "radius").number_at(1));
                const auto center = world(xy(child(shape, "center")));
                part.bounds.include(center + Point{r, r});
                part.bounds.include(center - Point{r, r});
            }
        }
    }
    const Point margin{mm, mm};
    part.bounds = {part.bounds.lo - margin, part.bounds.hi + margin};
    return part;
}

struct Wire {
    const Node *start, *end;
    Point a, b;
    bool fixed;
};

struct Layout {
    Box page, title;
    std::map<std::string, Part> parts;
    std::vector<Wire> wires;
    std::vector<Box> obstacles;
    std::vector<std::pair<Point, std::string>> anchors;
    std::map<std::string, std::string> blocked;

    Layout(const Node& root, const Selection& selection);
    std::string move(const std::string& id, Part& part);
    std::string render(std::string text) const;
};

Point paper_size(const Node& paper) {
    const auto& name = paper.atom_at(1);
    if (name == "User") return {units(paper.number_at(2)), units(paper.number_at(3))};
    const std::map<std::string, Point> sizes{
        {"A0", {1189, 841}}, {"A1", {841, 594}}, {"A2", {594, 420}},
        {"A3", {420, 297}}, {"A4", {297, 210}}, {"A5", {210, 148}}};
    if (!sizes.contains(name)) throw std::invalid_argument("Unsupported paper " + name);
    auto [x, y] = sizes.at(name);
    if (paper.size() > 2 && paper.atom_at(2) == "portrait") std::swap(x, y);
    return {x * mm, y * mm};
}

Layout::Layout(const Node& root, const Selection& selection) {
    const auto size = paper_size(child(root, "paper"));
    const Point border{10 * mm, 10 * mm};
    page = {border, size - border};
    title = {page.hi - Point{units(selection.title_width), units(selection.title_height)}, size};
    if (title.lo.x >= page.hi.x || title.lo.y >= page.hi.y)
        throw std::invalid_argument("Invalid title block.");
    std::map<std::string, const Node*> libs;
    if (auto* definitions = root.find("lib_symbols"))
        for (auto* lib : definitions->find_all("symbol")) libs.emplace(lib->atom_at(1), lib);

    for (const auto& n : root.items) {
        if (!n.is_list) continue;
        const auto& kind = n.head();
        const auto id = field(n, "uuid");
        const bool fixed = selection.fixed.contains(id) || flag(n, "locked");
        if (kind == "symbol") {
            auto key = field(n, "lib_id");
            if (n.find("lib_name")) key = field(n, "lib_name");
            if (!libs.contains(key)) throw std::invalid_argument("Missing library symbol " + key);
            parts.emplace(id, read_part(n, *libs.at(key)));
            if (fixed) blocked[id] = "Symbol is fixed.";
        } else if (kind == "wire") {
            auto pts = child(n, "pts").find_all("xy");
            if (pts.size() != 2) throw std::invalid_argument("Expected a two-point wire.");
            wires.push_back({pts[0], pts[1], xy(*pts[0]), xy(*pts[1]), fixed});
        } else if (n.find("at")) {
            Box box{at(n), at(n)};
            anchors.emplace_back(at(n), kind);
            if (kind == "bus_entry") anchors.emplace_back(at(n) + xy(child(n, "size")), kind);
            if (n.find("size")) box.include(at(n) + xy(*n.find("size")));
            if (kind == "text" || kind == "label" || kind.ends_with("_label") || kind == "netclass_flag")
                include_text(box, n, n.atom_at(1).size());
            for (auto* pin : n.find_all("pin")) {
                anchors.emplace_back(at(*pin), "sheet pin");
                box.include(at(*pin));
                include_text(box, *pin, pin->atom_at(1).size());
            }
            fields(box, n);
            obstacles.push_back(box);
        } else if (auto* pts = n.find("pts")) {
            const auto points = pts->find_all("xy");
            if (points.empty()) throw std::invalid_argument("Empty schematic polyline.");
            Box box{xy(*points.front()), xy(*points.front())};
            for (auto* point : points) box.include(xy(*point));
            obstacles.push_back(box);
            if (kind == "bus")
                for (auto* point : points) anchors.emplace_back(xy(*point), kind);
        } else if (n.find("start") && n.find("end")) {
            auto box = span(xy(child(n, "start")), xy(child(n, "end")));
            if (n.find("mid")) box.include(xy(child(n, "mid")));
            obstacles.push_back(box);
        }
    }
}

bool contains(Box box, Point p) { return box.touches({p, p}); }

// Only trim terminal segments, never extend them or add a bend. Each attached
// pin contributes a wire to the Manhattan cost. A move of n grid steps saves
// n steps per wire, so try the longest common trim first. The swept interval
// must contain no other contact, including a bare crossing or a bus entry.
std::string Layout::move(const std::string& id, Part& part) {
    if (blocked.contains(id)) return blocked.at(id);
    if (part.bounds.touches(title)) return "Symbol occupies the reserved title block.";
    if (part.pins.empty()) return "No library pins to verify.";
    std::map<Wire*, Point*> ends;
    Point step{};
    Distance limit = std::max(page.hi.x, page.hi.y) / grid;
    for (auto pin : part.pins) {
        for (const auto& [anchor, kind] : anchors)
            if (anchor == pin) return "Pin coincides with " + kind + ".";
        for (const auto& [key, other] : parts)
            if (key != id && std::find(other.pins.begin(), other.pins.end(), pin) != other.pins.end())
                return "Shared pin contact with " + key + ".";
        for (auto& wire : wires) {
            if (!contains(span(wire.a, wire.b), pin)) continue;
            if (wire.fixed) return "Pin touches a fixed wire.";
            if (pin != wire.a && pin != wire.b) return "Pin lies inside a wire span.";
            auto* end = pin == wire.a ? &wire.a : &wire.b;
            auto vector = (end == &wire.a ? wire.b : wire.a) - pin;
            if ((vector.x == 0) == (vector.y == 0)) return "Diagonal or zero-length wire.";
            const auto length = std::abs(vector.x) + std::abs(vector.y);
            Point direction{vector.x / length * grid, vector.y / length * grid};
            if (!ends.empty() && step != direction) return "Wires require different move directions.";
            ends[&wire] = end;
            step = direction;
            limit = std::min(limit, (length - 1) / grid);
        }
    }

    auto clear = [&](Point d) {
        const auto box = part.bounds.shifted(d);
        if (!contains(page, box.lo) || !contains(page, box.hi) || box.touches(title)) return false;
        for (const auto& obstacle : obstacles)
            if (box.touches(obstacle)) return false;
        for (const auto& [key, other] : parts)
            if (key != id && box.touches(other.bounds)) return false;
        for (auto& wire : wires)
            if (!ends.contains(&wire) && box.touches(span(wire.a, wire.b))) return false;
        for (const auto& [wire, end] : ends) {
            auto swept = span(*end, *end + d);
            for (const auto& anchor : anchors)
                if (contains(swept, anchor.first)) return false;
            for (const auto& [key, other] : parts)
                if (key != id)
                    for (auto pin : other.pins)
                        if (contains(swept, pin)) return false;
            for (const auto& other : wires)
                if (&other != wire && swept.touches(span(other.a, other.b))) return false;
        }
        return true;
    };

    Point delta{};
    if (ends.empty()) {
        if (clear({})) return "No wire or collision to improve.";
        // Resolve field collisions on unconnected parts by the nearest clear
        // horizontal or vertical translation, with a stable tie order.
        for (Distance r = grid; r <= limit * grid && delta == Point{}; r += grid)
            for (Point d : {Point{r, 0}, Point{-r, 0}, Point{0, r}, Point{0, -r}})
                if (clear(d)) {
                    delta = d;
                    break;
                }
    } else {
        for (Distance n = limit; n > 0; --n) {
            Point d{step.x * n, step.y * n};
            if (clear(d)) {
                delta = d;
                break;
            }
        }
    }
    if (delta == Point{}) return "No clear grid position preserves the wire contacts.";
    for (auto& entry : ends) *entry.second = *entry.second + delta;
    for (auto& pin : part.pins) pin = pin + delta;
    part.bounds = part.bounds.shifted(delta);
    part.delta = part.delta + delta;
    return {};
}

std::string decimal(Distance n) {
    auto magnitude = std::abs(n);
    auto text = std::to_string(magnitude / mm) + "." + std::to_string(mm + magnitude % mm).substr(1);
    while (text.back() == '0') text.pop_back();
    if (text.back() == '.') text.pop_back();
    if (n < 0) text.insert(text.begin(), '-');
    return text;
}

std::string Layout::render(std::string text) const {
    // Replace just the number atoms. Keep stroke, UUID, comments and whitespace.
    std::map<std::size_t, std::pair<std::size_t, std::string>> edits;
    auto patch = [&](const Node& pos, Point p) {
        auto number = [&](std::size_t i, Distance value) {
            const auto& a = pos.items.at(i);
            if (units(pos.number_at(i)) != value)
                edits.emplace(a.byte_start, std::make_pair(a.byte_end - a.byte_start, decimal(value)));
        };
        number(1, p.x);
        number(2, p.y);
    };
    for (const auto& [key, part] : parts) {
        if (part.delta == Point{}) continue;
        patch(child(*part.node, "at"), at(*part.node) + part.delta);
        for (auto* prop : part.node->find_all("property"))
            if (auto* pos = prop->find("at")) patch(*pos, xy(*pos) + part.delta);
    }
    for (const auto& wire : wires) {
        patch(*wire.start, wire.a);
        patch(*wire.end, wire.b);
    }
    for (auto it = edits.rbegin(); it != edits.rend(); ++it)
        text.replace(it->first, it->second.first, it->second.second);
    return text;
}

auto errors(SchematicEditor& editor, const std::string& cli) {
    editor.run_erc(cli);
    std::multiset<std::tuple<std::string, std::string, std::string, std::string>> result;
    for (const auto& m : editor.markers())
        if (m.severity == "error") result.emplace(m.sheet.uuid_path, m.item_uuid, m.type, m.description);
    return result;
}

}  // namespace

SchematicArrangement::PinGroups SchematicArrangement::pin_groups(const std::string& root, const Files& files) {
    PinGroups groups;
    auto netlist = extract_schematic_netlist_memory(root, files);
    for (const auto& component : netlist.components) {
        auto path = "/" + netlist.root_uuid + component.path;
        for (const auto& pin : component.pins) {
            // Do not combine unconnected singletons into a fictitious net.
            auto key = pin.net_name.empty() ? "open:" + path + ":" + pin.number : "net:" + pin.net_name;
            groups[key].emplace(path, pin.number);
        }
    }
    return groups;
}

SchematicArrangement::SchematicArrangement(const std::string& root, const Files& files, const Selection& selection,
                                           const std::string& cli, const std::string& settings)
    : before_(files), file_(selection.file), after_(files.at(file_)) {
    SchematicEditor original(root, files, settings);
    impact_ = original.preview(file_);
    const auto tree = parse_kicad_sexpr(after_);
    Layout layout(tree, selection);
    // Each move strictly reduces total wire length or clears a collision.
    // Revisit blocked neighbours until another pass cannot change geometry.
    bool moved;
    do {
        moved = false;
        for (const auto& id : selection.symbols) {
            auto part = layout.parts.find(id);
            if (part == layout.parts.end()) {
                skipped_[id] = "Not a symbol on the selected sheet.";
                continue;
            }
            auto reason = layout.move(id, part->second);
            if (reason.empty()) moved = true;
            if (part->second.delta == Point{}) skipped_[id] = reason;
            else skipped_.erase(id);
        }
    } while (moved);

    after_ = layout.render(after_);
    if (!changed()) return;
    auto candidate = files;
    candidate.at(file_) = after_;
    if (pin_groups(root, files) != pin_groups(root, candidate))
        throw std::runtime_error("Arrangement changed a schematic pin group.");
    if (!cli.empty()) {
        SchematicEditor updated(root, candidate, settings);
        const auto prior = errors(original, cli);
        const auto next = errors(updated, cli);
        if (!std::includes(prior.begin(), prior.end(), next.begin(), next.end()))
            throw std::runtime_error("Arrangement added a KiCad ERC error.");
    }
}

bool SchematicArrangement::apply(Files& files, const SheetImpact& confirmed) const {
    if (confirmed != impact_ || files != before_ || !changed()) return false;
    files.at(file_) = after_;
    return true;
}

bool SchematicArrangement::undo(Files& files) const {
    if (!changed() || !files.contains(file_) || files.at(file_) != after_) return false;
    files.at(file_) = before_.at(file_);
    return true;
}

}  // namespace kr
