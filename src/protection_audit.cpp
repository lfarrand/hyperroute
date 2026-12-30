// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/protection_audit.hpp"
#include "board_shapes.hpp"
#include "copper_graph.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>

namespace kr {

namespace {

// Less than the 1 nm grid of a KiCad board.
constexpr double kContactTolUm = 5e-4;
constexpr double kPi = 3.14159265358979323846;

using LayerMask = detail::CopperLayerMask;
using Copper = detail::CopperPiece;
using ObjectType = detail::CopperObjectType;
using Node = detail::CopperNode;
using Part = detail::CopperPart;
using Edge = detail::CopperEdge;
using Links = detail::CopperLinks;
using BoardGraph = detail::CopperGraph;
using Reach = detail::CopperReach;

Vec2 rotate_on_board(Vec2 p, double deg) {
    const double rad = deg * kPi / 180.0;
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

// The frame of a footprint, a pad or the board.
struct Frame {
    Vec2 origin;
    double deg = 0.0;

    Vec2 operator()(Vec2 p) const { return origin + (deg == 0.0 ? p : rotate_on_board(p, deg)); }
    Shape rect(double hx, double hy) const {
        const Frame& f = *this;
        return Shape::polygon({f({-hx, -hy}), f({hx, -hy}), f({hx, hy}), f({-hx, hy})});
    }
};

const std::string& atom_text(const KiCadSExpr& node, std::size_t i) {
    static const std::string empty;
    return i < node.size() && !node.items[i].is_list ? node.items[i].atom : empty;
}

std::optional<double> number_of(const KiCadSExpr& node, std::size_t i) {
    const std::string& text = atom_text(node, i);
    double value = 0.0;
    const auto [end, error] = kr::from_chars_double(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

bool flag_is_set(const KiCadSExpr* node, std::string_view key) {
    const KiCadSExpr* flag = node ? node->find(key) : nullptr;
    return flag && (flag->size() < 2 || atom_text(*flag, 1) != "no");
}

double length_um(const KiCadSExpr& node, std::string_view key) {
    const KiCadSExpr* n = node.find(key);
    return n ? 1000.0 * number_of(*n, 1).value_or(0.0) : 0.0;
}

std::optional<Vec2> point_um(const KiCadSExpr* node) {
    const auto x = node ? number_of(*node, 1) : std::nullopt;
    const auto y = node ? number_of(*node, 2) : std::nullopt;
    if (!x || !y) return std::nullopt;
    return Vec2{*x * 1000.0, *y * 1000.0};
}

bool is_point(const std::string& head) {
    return head == "xy" || head == "start" || head == "mid" || head == "end" || head == "center";
}

// The largest distance from the pad or via center to copper in the record.
double largest_reach_um(const KiCadSExpr& node) {
    double size = 0.0, offset = 0.0, coordinate = 0.0, width = 0.0;
    const auto visit = [&](const auto& self, const KiCadSExpr& n) -> void {
        const std::string& head = n.head();
        const auto extend = [&](double& value) {
            const auto p = point_um(&n);
            value = std::max(value, p ? norm(*p) : std::abs(number_of(n, 1).value_or(0.0)) * 2000.0);
        };
        if (head == "size" || head == "rect_delta") extend(size);
        else if (head == "offset") extend(offset);
        else if (head == "width") extend(width);
        else if (is_point(head)) extend(coordinate);
        for (const auto& child : n.items)
            if (child.is_list) self(self, child);
    };
    visit(visit, node);
    // A circle or an arc stays in three times the distance to its points.
    return size + offset + 3.0 * coordinate + width;
}

// ---------------------------------------------------------------------------
// Copper graphics
// ---------------------------------------------------------------------------

void add_arc(Node& out, const KiCadArc& arc, LayerMask mask, bool certain) {
    const auto inner = arc.chords(false);
    const auto outer = arc.chords(true);
    // The outer width is larger by two times the arc height. Remove the same amount for the inner width.
    const double inner_width = 2.0 * arc.width_um - outer.front().width_um;
    if (certain && inner_width > 0.0)
        for (const auto& c : inner) out.add(Shape::capsule(c.start_um, c.end_um, 0.5 * inner_width), mask, true);
    for (const auto& c : outer) out.add(Shape::capsule(c.start_um, c.end_um, 0.5 * c.width_um), mask, false);
}

// Add a line, rectangle, circle, polygon or arc. Return false for all other records.
bool add_exact_graphic(Node& out, const KiCadSExpr& item, const Frame& frame, LayerMask mask) {
    const std::string& head = item.head();
    const std::string kind = head.substr(std::min(head.size(), head.find('_') + 1));
    const KiCadSExpr* stroke = item.find("stroke");
    const double width = length_um(stroke ? *stroke : item, "width");
    const KiCadSExpr* style = stroke ? stroke->find("type") : nullptr;
    const bool solid = !style || atom_text(*style, 1) == "solid" || atom_text(*style, 1) == "default";
    const KiCadSExpr* fill = item.find("fill");
    const std::string fill_text = fill ? atom_text(*fill, 1) : kind == "poly" ? "yes" : "unknown";
    const bool filled = fill_text == "yes" || fill_text == "solid";
    const bool open = fill_text == "no" || fill_text == "none";
    const double r = 0.5 * width;

    const auto add_polygon = [&](const std::vector<Vec2>& pts, bool certain) {
        if (!open) out.add(Shape::polygon(pts), mask, filled && certain);
        if (r <= 0.0) return;
        for (std::size_t i = 0; i < pts.size(); ++i)
            out.add(Shape::capsule(pts[i], pts[(i + 1) % pts.size()], r), mask, solid && certain);
    };

    const auto start = point_um(item.find("start"));
    const auto end = point_um(item.find("end"));
    if (kind == "line" && start && end) {
        if (r > 0.0) out.add(Shape::capsule(frame(*start), frame(*end), r), mask, solid);
        return true;
    }
    if (kind == "rect" && start && end) {
        // A rectangle with round corners has less copper.
        add_polygon({frame(*start), frame({end->x, start->y}), frame(*end), frame({start->x, end->y})},
                    length_um(item, "radius") <= 0.0);
        return true;
    }
    if (const auto center = point_um(item.find("center")); kind == "circle" && center && end) {
        const double radius = norm(*end - *center);
        if (!open && radius > 0.0) out.add(Shape::circle(frame(*center), radius), mask, filled);
        if (r > 0.0) {
            Shape ring = Shape::circle(frame(*center), radius + r);
            if (radius > r) ring.holes.push_back(Shape::circle(frame(*center), radius - r));
            out.add(std::move(ring), mask, solid);
        }
        return true;
    }
    if (const KiCadSExpr* list = item.find("pts"); kind == "poly" && list) {
        std::vector<Vec2> pts;
        for (std::size_t i = 1; i < list->size(); ++i) {
            const auto p = list->items[i].head() == "xy" ? point_um(&list->items[i]) : std::nullopt;
            if (!p) return false;
            pts.push_back(frame(*p));
        }
        if (pts.size() < 3) return false;
        add_polygon(pts, true);
        return true;
    }
    if (const auto mid = point_um(item.find("mid")); kind == "arc" && start && mid && end) {
        KiCadArc arc;
        arc.start_um = frame(*start);
        arc.mid_um = frame(*mid);
        arc.end_um = frame(*end);
        arc.width_um = width;
        if (r > 0.0) add_arc(out, arc, mask, solid);
        return true;
    }
    return false;
}

bool is_text(const KiCadSExpr& item) {
    return item.head() == "gr_text" || item.head() == "fp_text" || item.head() == "property";
}

bool is_hidden(const KiCadSExpr& item) {
    const auto hidden = [](const KiCadSExpr& n) {
        return flag_is_set(&n, "hide") ||
               std::any_of(n.items.begin(), n.items.end(),
                           [](const KiCadSExpr& c) { return !c.is_list && !c.quoted && c.atom == "hide"; });
    };
    const KiCadSExpr* effects = item.find("effects");
    return hidden(item) || (effects && hidden(*effects));
}

void add_text_extent(Node& out, const KiCadSExpr& item, const Frame& frame, LayerMask mask) {
    const KiCadSExpr* at = item.find("at");
    const auto pos = point_um(at);
    if (!pos || is_hidden(item)) return;
    const KiCadSExpr* effects = item.find("effects");
    const KiCadSExpr* font = effects ? effects->find("font") : nullptr;
    const auto size = point_um(font ? font->find("size") : nullptr);
    const double glyph = size ? std::max(size->x, size->y) : 1000.0;
    const std::string& text = atom_text(item, item.head() == "gr_text" ? 1 : 2);
    const double lines = 1.0 + static_cast<double>(std::count(text.begin(), text.end(), '\n'));
    // A text variable can become a longer text.
    const std::size_t count = text.size() + (text.find("${") == std::string::npos ? 1 : 40);
    const Frame text_frame{frame(*pos), number_of(*at, 3).value_or(0.0)};
    out.add(text_frame.rect(1.2 * glyph * static_cast<double>(count), 1.7 * glyph * lines), mask, false);
}

// Text, curves, dimensions, tables and barcodes: add an area that contains the copper.
void add_graphic_extent(Node& out, const KiCadSExpr& item, const Frame& frame, LayerMask mask) {
    Box box;
    const auto visit = [&](const auto& self, const KiCadSExpr& n) -> void {
        if (is_text(n)) {
            add_text_extent(out, n, frame, mask);
            return;
        }
        if (const auto p = point_um(&n); p && (is_point(n.head()) || n.head() == "at")) box.add(frame(*p));
        for (const auto& child : n.items)
            if (child.is_list) self(self, child);
    };
    visit(visit, item);
    if (box.empty()) return;
    const KiCadSExpr* stroke = item.find("stroke");
    const KiCadSExpr* size = item.find("size");
    double margin = std::abs(length_um(item, "height")) + length_um(stroke ? *stroke : item, "width") + 1.0;
    if (size) margin += 2000.0 * std::max(number_of(*size, 1).value_or(0.0), number_of(*size, 2).value_or(0.0));
    box = box.inflated(margin);
    out.add(Shape::rect(box.x0, box.y0, box.x1, box.y1), mask, false);
}

// ---------------------------------------------------------------------------
// Pads
// ---------------------------------------------------------------------------

void add_pad_copper(Node& out, const KiCadPad& pad, const KiCadSExpr* record, LayerMask mask, bool certain) {
    const Frame frame{pad.position_um + rotate_on_board(pad.drill_offset_um, pad.rotation_deg), pad.rotation_deg};
    const double hx = 0.5 * pad.size_um.x;
    const double hy = 0.5 * pad.size_um.y;
    const std::string shape = record && !record->find("padstack") ? pad.pad_shape : "unknown";
    if (shape == "circle" || shape == "oval" || shape == "rect") {
        out.add(pad.copper_shape_world(), mask, certain);
        return;
    }
    if (shape == "roundrect" && record->find("roundrect_rratio")) {
        const KiCadSExpr* corners = record->find("chamfer");
        const bool chamfer = corners && corners->size() > 1;
        double ratio = std::clamp(number_of(*record->find("roundrect_rratio"), 1).value_or(0.0), 0.0, 0.5);
        if (chamfer) {
            const KiCadSExpr* cut = record->find("chamfer_ratio");
            ratio = std::max(ratio, cut ? std::clamp(number_of(*cut, 1).value_or(0.0), 0.0, 0.5) : 0.5);
        }
        const double r = ratio * std::min(pad.size_um.x, pad.size_um.y);
        out.add(frame.rect(hx, hy - r), mask, certain);
        out.add(frame.rect(hx - r, hy), mask, certain);
        if (chamfer) {
            out.add(frame.rect(hx, hy), mask, false);
            return;
        }
        for (const Vec2 c : {Vec2{hx - r, hy - r}, Vec2{r - hx, hy - r}, Vec2{r - hx, r - hy}, Vec2{hx - r, r - hy}})
            out.add(Shape::circle(frame(c), r), mask, certain);
        return;
    }
    if (shape == "trapezoid") {
        const Vec2 delta = point_um(record->find("rect_delta")).value_or(Vec2{});
        const double dx = 0.5 * std::abs(delta.y);
        const double dy = 0.5 * std::abs(delta.x);
        if (hx > dx && hy > dy) out.add(frame.rect(hx - dx, hy - dy), mask, certain);
        out.add(frame.rect(hx + dx, hy + dy), mask, false);
        return;
    }
    if (const KiCadSExpr* primitives = record ? record->find("primitives") : nullptr;
        shape == "custom" && primitives) {
        const KiCadSExpr* options = record->find("options");
        const KiCadSExpr* anchor = options ? options->find("anchor") : nullptr;
        out.add(Shape::circle(frame({}), std::min(hx, hy)), mask, certain);
        out.add(frame.rect(hx, hy), mask, certain && anchor && atom_text(*anchor, 1) == "rect");
        Node drawn;
        for (const auto& item : primitives->items)
            if (item.is_list && !add_exact_graphic(drawn, item, frame, mask))
                add_graphic_extent(drawn, item, frame, mask);
        for (auto& c : drawn.copper) out.add(std::move(c.shape), mask, certain && c.certain);
        return;
    }
    // The exact shape is not known. The record gives the largest possible extent.
    out.add(Shape::circle(pad.position_um, record ? largest_reach_um(*record) : std::hypot(hx, hy)), mask, false);
}

// ---------------------------------------------------------------------------
// Contacts
// ---------------------------------------------------------------------------

bool boxes_touch(const Box& a, const Box& b) {
    return a.x0 <= b.x1 + kContactTolUm && b.x0 <= a.x1 + kContactTolUm && a.y0 <= b.y1 + kContactTolUm &&
           b.y0 <= a.y1 + kContactTolUm;
}

struct Side {
    Vec2 a;
    Vec2 b;
    Box box;
};

// The polygon sides that are near the other shape, from left to right.
std::vector<Side> sides_near(const std::vector<Vec2>& pts, const Box& other) {
    std::vector<Side> out;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        Side s{pts[i], pts[(i + 1) % pts.size()], {}};
        s.box.add(s.a);
        s.box.add(s.b);
        if (boxes_touch(s.box, other)) out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [](const Side& a, const Side& b) { return a.box.x0 < b.box.x0; });
    return out;
}

bool copper_touches(const Copper& a, const Copper& b) {
    const Shape& s = a.shape;
    const Shape& t = b.shape;
    const bool s_polygon = s.kind == Shape::Kind::Polygon;
    const bool t_polygon = t.kind == Shape::Kind::Polygon;
    if (!s_polygon && t_polygon) return copper_touches(b, a);
    if (!s_polygon || !s.holes.empty() || !t.holes.empty()) return dist_shape_shape(s, t) <= kContactTolUm;
    // A zone fill can have many thousand sides. Compare only the sides near the other shape.
    const auto near_s = sides_near(s.pts, b.box);
    if (!t_polygon) {
        if (point_in_polygon(t.a, s.pts)) return true;
        const Vec2 end = t.kind == Shape::Kind::Circle ? t.a : t.b;
        return std::any_of(near_s.begin(), near_s.end(), [&](const Side& side) {
            return dist_segment_segment(side.a, side.b, t.a, end) <= t.r + kContactTolUm;
        });
    }
    if (point_in_polygon(s.pts.front(), t.pts) || point_in_polygon(t.pts.front(), s.pts)) return true;
    const auto near_t = sides_near(t.pts, a.box);
    for (const auto& p : near_s) {
        for (const auto& q : near_t) {
            if (q.box.x0 > p.box.x1 + kContactTolUm) break;
            if (boxes_touch(p.box, q.box) && dist_segment_segment(p.a, p.b, q.a, q.b) <= kContactTolUm) return true;
        }
    }
    return false;
}

void add_link(Links& links, int a, int b, bool certain, int part) {
    detail::add_copper_link(links, a, b, certain, part);
}

void find_contacts(BoardGraph& graph) {
    struct Piece {
        int node;
        const Copper* copper;
    };
    std::vector<Piece> pieces;
    for (std::size_t i = 0; i < graph.nodes.size(); ++i)
        for (const auto& c : graph.nodes[i].copper) pieces.push_back({static_cast<int>(i), &c});
    std::stable_sort(pieces.begin(), pieces.end(),
                     [](const Piece& a, const Piece& b) { return a.copper->box.x0 < b.copper->box.x0; });
    std::map<std::pair<int, int>, bool> contacts;  // Value: the contact is certain.
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const Piece& p = pieces[i];
        const Node& a = graph.nodes[static_cast<std::size_t>(p.node)];
        for (std::size_t j = i + 1; j < pieces.size(); ++j) {
            const Piece& q = pieces[j];
            if (q.copper->box.x0 > p.copper->box.x1 + kContactTolUm) break;
            if (p.node == q.node || !(p.copper->layers & q.copper->layers) ||
                !boxes_touch(p.copper->box, q.copper->box))
                continue;
            const Node& b = graph.nodes[static_cast<std::size_t>(q.node)];
            if ((a.unfilled_zone || b.unfilled_zone) && a.net != b.net) continue;
            const bool certain = p.copper->certain && q.copper->certain;
            const std::pair<int, int> key = std::minmax(p.node, q.node);
            const auto known = contacts.find(key);
            if (known != contacts.end() && (known->second || !certain)) continue;
            if (copper_touches(*p.copper, *q.copper)) contacts[key] = certain;
        }
    }
    graph.contacts.assign(graph.size(), {});
    for (const auto& [key, certain] : contacts) add_link(graph.contacts, key.first, key.second, certain, -1);
}

// ---------------------------------------------------------------------------
// Board graph
// ---------------------------------------------------------------------------

class GraphBuilder {
public:
    explicit GraphBuilder(const KiCadPcb& pcb) : pcb_(pcb) {
        graph_.layer_names = pcb.copper_layer_names();
        for (std::size_t i = 0; i < graph_.layer_names.size() && i < 64; ++i)
            layer_bits_[graph_.layer_names[i]] = LayerMask{1} << i;
    }

    BoardGraph build() {
        add_parts();
        for (const auto& s : pcb_.segments) {
            Node n = object(ObjectType::Track, s.net_name, s.uuid);
            if (s.width_um > 0.0) n.add(Shape::capsule(s.start_um, s.end_um, 0.5 * s.width_um), mask({s.layer}), true);
            keep(std::move(n));
        }
        for (const auto& a : pcb_.arcs) {
            Node n = object(ObjectType::Arc, a.net_name, a.uuid);
            add_arc(n, a, mask({a.layer}), true);
            keep(std::move(n));
        }
        for (const auto& v : pcb_.vias) add_via(v);
        for (const auto& z : pcb_.zones) add_zone(z);
        for (const auto& item : pcb_.root.items) add_graphic(item, {}, "");
        sort_nodes();
        find_contacts(graph_);
        return std::move(graph_);
    }

private:
    static Node object(ObjectType type, const std::string& net, const std::string& uuid) {
        Node n;
        n.type = type;
        n.net = net;
        n.uuid = uuid;
        return n;
    }

    LayerMask mask(const std::vector<std::string>& names) const {
        LayerMask out = 0;
        for (const auto& name : names)
            if (const auto it = layer_bits_.find(name); it != layer_bits_.end()) out |= it->second;
        return out;
    }

    LayerMask record_mask(const KiCadSExpr& item) const {
        LayerMask out = 0;
        for (const char* key : {"layer", "layers"}) {
            const KiCadSExpr* list = item.find(key);
            for (std::size_t i = 1; list && i < list->size(); ++i) {
                const std::string& name = atom_text(*list, i);
                if (name == "*.Cu") out |= mask(graph_.layer_names);
                else if (name == "F&B.Cu") out |= mask({"F.Cu", "B.Cu"});
                else out |= mask({name});
            }
        }
        return out;
    }

    void keep(Node n) {
        if (n.copper.empty()) return;
        if (n.type != ObjectType::Pad) n.pos = {0.5 * (n.box.x0 + n.box.x1), 0.5 * (n.box.y0 + n.box.y1)};
        graph_.nodes.push_back(std::move(n));
    }

    void add_parts() {
        for (const auto& fp : pcb_.footprints) graph_.parts.emplace_back().footprint = &fp;
        std::stable_sort(graph_.parts.begin(), graph_.parts.end(), [](const Part& a, const Part& b) {
            const auto key = [](const KiCadFootprint& f) {
                return std::tie(f.reference, f.position_um.x, f.position_um.y, f.uuid);
            };
            return key(*a.footprint) < key(*b.footprint);
        });
        for (std::size_t i = 0; i < graph_.parts.size(); ++i) {
            Part& part = graph_.parts[i];
            const KiCadFootprint& fp = *part.footprint;
            if (i > 0 && graph_.parts[i - 1].footprint->reference == fp.reference)
                part.unique_ref = graph_.parts[i - 1].unique_ref = false;
            const KiCadSExpr& record = pcb_.root.items.at(fp.top_level_index);
            const auto pad_records = record.find_all("pad");
            for (std::size_t p = 0; p < fp.pads.size(); ++p)
                add_pad(static_cast<int>(i), fp.pads[p], p < pad_records.size() ? pad_records[p] : nullptr);
            if (const KiCadSExpr* flag = record.find("duplicate_pad_numbers_are_jumpers"))
                part.same_numbers_joined = atom_text(*flag, 1) == "yes";
            if (const KiCadSExpr* groups = record.find("jumper_pad_groups")) {
                for (const auto& group : groups->items) {
                    if (!group.is_list) continue;
                    auto& names = part.jumper_groups.emplace_back();
                    for (const auto& name : group.items) names.push_back(name.atom);
                }
            }
            if (const KiCadSExpr* groups = record.find("net_tie_pad_groups")) {
                for (std::size_t g = 1; g < groups->size(); ++g) {
                    if (groups->items[g].is_list) continue;
                    const std::string& raw = groups->items[g].atom;
                    auto& names = part.net_tie_groups.emplace_back();
                    std::size_t start = 0;
                    while (start <= raw.size()) {
                        const std::size_t comma = raw.find(',', start);
                        const std::size_t end = comma == std::string::npos ? raw.size() : comma;
                        std::string_view tok(raw.data() + start, end - start);
                        while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
                        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t')) tok.remove_suffix(1);
                        if (!tok.empty()) names.emplace_back(tok);
                        if (comma == std::string::npos) break;
                        start = comma + 1;
                    }
                    if (names.size() < 2) part.net_tie_groups.pop_back();
                }
            }
            const Frame frame{fp.position_um, fp.rotation_deg};
            for (const auto& item : record.items) {
                if (item.head() == "zone") add_zone(read_part_zone(item));
                else add_graphic(item, frame, fp.reference);
            }
        }
    }

    void add_pad(int part, const KiCadPad& pad, const KiCadSExpr* record) {
        Node base = object(ObjectType::Pad, pad.net_name, pad.uuid);
        base.part = part;
        base.ref = pad.footprint_ref;
        base.pad = pad.pad_number;
        base.pos = pad.position_um;
        const LayerMask layers = mask(pad.copper_layers);
        if (pad.pad_type == "thru_hole") {
            // The plated hole joins all layers. An unused layer can have no ring.
            Node n = base;
            add_pad_copper(n, pad, record, layers, !flag_is_set(record, "remove_unused_layers"));
            double hole = pad.drill_um;
            const KiCadSExpr* drill = record ? record->find("drill") : nullptr;
            if (drill && atom_text(*drill, 1) == "oval" && number_of(*drill, 3))
                hole = std::min(hole, *number_of(*drill, 3) * 1000.0);
            if (hole > 0.0) n.add(Shape::circle(pad.position_um, 0.5 * hole), mask(graph_.layer_names), true);
            keep(std::move(n));
            return;
        }
        const bool bare_hole = pad.pad_type == "np_thru_hole";
        if (bare_hole && std::max(pad.size_um.x, pad.size_um.y) <= pad.drill_um) return;
        for (const auto& name : graph_.layer_names) {
            const LayerMask layer = layers & mask({name});
            if (!layer) continue;
            Node n = base;
            add_pad_copper(n, pad, record, layer, !bare_hole);
            keep(std::move(n));
        }
    }

    void add_via(const KiCadVia& v) {
        Node n = object(ObjectType::Via, v.net_name, v.uuid);
        const LayerMask layers = mask(v.span_layers);
        double radius = 0.5 * v.size_um;
        if (!v.padstack_raw.empty()) radius = std::max(radius, largest_reach_um(parse_kicad_sexpr(v.padstack_raw)));
        if (radius > 0.0)
            n.add(Shape::circle(v.position_um, radius), layers, v.padstack_raw.empty() && !v.remove_unused_layers);
        if (v.drill_um > 0.0) n.add(Shape::circle(v.position_um, 0.5 * v.drill_um), layers, true);
        keep(std::move(n));
    }

    void add_zone(const KiCadZone& z) {
        if (z.is_keepout) return;
        LayerMask filled = 0;
        for (const auto& f : z.filled_polygons) {
            Node n = object(ObjectType::Zone, z.net_name, z.uuid);
            n.add(Shape::polygon(f.pts_um), mask({f.layer}), true);
            filled |= n.layers;
            keep(std::move(n));
        }
        if (z.net_name.empty() || z.outline_um.size() < 3) return;
        for (const auto& layer : z.layers) {
            if (mask({layer}) & filled) continue;
            Node n = object(ObjectType::Zone, z.net_name, z.uuid);
            n.unfilled_zone = true;
            n.add(z.area(), mask({layer}), false);
            keep(std::move(n));
        }
    }

    std::string record_net(const KiCadSExpr& item) const {
        const KiCadSExpr* net = item.find("net");
        if (!net || net->size() < 2) return "";
        const auto id = net->items[1].quoted ? std::nullopt : number_of(*net, 1);
        const KiCadNet* known = id ? pcb_.find_net_by_id(static_cast<int>(*id)) : nullptr;
        return known ? known->name : atom_text(*net, 1);
    }

    // The board reader does not read the zones in a footprint. KiCad writes them in board coordinates.
    KiCadZone read_part_zone(const KiCadSExpr& item) const {
        KiCadZone z;
        z.is_keepout = item.find("keepout") != nullptr;
        z.net_name = record_net(item);
        if (const KiCadSExpr* uuid = item.find("uuid")) z.uuid = atom_text(*uuid, 1);
        const LayerMask layers = record_mask(item);
        for (const auto& name : graph_.layer_names)
            if (layers & mask({name})) z.layers.push_back(name);
        const auto read_points = [](const KiCadSExpr* owner) {
            std::vector<Vec2> pts;
            if (const KiCadSExpr* list = owner ? owner->find("pts") : nullptr)
                for (const KiCadSExpr* xy : list->find_all("xy"))
                    if (const auto p = point_um(xy)) pts.push_back(*p);
            return pts;
        };
        auto rings = read_zone_rings(item);
        z.outline_um = std::move(rings.outline_um);
        z.cutouts_um = std::move(rings.cutouts_um);
        for (const KiCadSExpr* record : item.find_all("filled_polygon")) {
            KiCadFilledPolygon f;
            if (const KiCadSExpr* layer = record->find("layer")) f.layer = atom_text(*layer, 1);
            f.pts_um = read_points(record);
            if (f.pts_um.size() >= 3) z.filled_polygons.push_back(std::move(f));
        }
        return z;
    }

    void add_graphic(const KiCadSExpr& item, const Frame& frame, const std::string& ref) {
        const std::string& head = item.head();
        const bool drawn = head.rfind("gr_", 0) == 0 || head.rfind("fp_", 0) == 0 || head == "property" ||
                           head == "dimension" || head == "table" || head == "barcode" || head == "target";
        const LayerMask layers = drawn ? record_mask(item) : 0;
        if (layers == 0) return;
        const KiCadSExpr* uuid = item.find("uuid");
        // Copper on two layers has no link through the board.
        for (const auto& name : graph_.layer_names) {
            const LayerMask layer = layers & mask({name});
            Node n = object(ObjectType::Graphic, record_net(item), uuid ? atom_text(*uuid, 1) : "");
            n.ref = ref;
            if (!add_exact_graphic(n, item, frame, layer)) add_graphic_extent(n, item, frame, layer);
            keep(std::move(n));
        }
    }

    // The order of the board records must not change the report.
    void sort_nodes() {
        const auto nm = [](double um) { return std::llround(um * 1000.0); };
        const auto key = [&](const Node& n) {
            return std::make_tuple(n.type, std::cref(n.ref), std::cref(n.pad), std::cref(n.net), n.layers,
                                   nm(n.pos.x), nm(n.pos.y), nm(n.box.x0), nm(n.box.y0), nm(n.box.x1), nm(n.box.y1),
                                   std::cref(n.uuid));
        };
        std::stable_sort(graph_.nodes.begin(), graph_.nodes.end(),
                         [&](const Node& a, const Node& b) { return key(a) < key(b); });
        for (std::size_t i = 0; i < graph_.nodes.size(); ++i) {
            const Node& n = graph_.nodes[i];
            if (n.part < 0) continue;
            Part& part = graph_.parts[static_cast<std::size_t>(n.part)];
            part.nodes.push_back(static_cast<int>(i));
            if (!n.pad.empty()) part.pads[n.pad].push_back(static_cast<int>(i));
        }
    }

    const KiCadPcb& pcb_;
    BoardGraph graph_;
    std::map<std::string, LayerMask> layer_bits_;
};

// ---------------------------------------------------------------------------
// Paths in parts
// ---------------------------------------------------------------------------

// The internal paths in one state. In a fault the switch paths of this state are open.
Links part_links(const BoardGraph& graph, const ProtectionCheckSpec& check, const ProtectionStateSpec& state,
                 const std::set<std::string>& endpoint_refs, bool fault, std::set<std::string>& notes) {
    Links links(graph.size());
    std::map<std::string, const ProtectionPartSpec*> declared;
    std::map<std::string, const ProtectionSwitchSpec*> switches;
    std::map<std::string, std::set<ProtectionPadPair>> all_states;  // Switch pairs of each state.
    std::set<std::string> conflicts;
    for (const auto& p : check.parts)
        if (!declared.emplace(p.ref, &p).second) conflicts.insert(p.ref);
    for (const auto& s : state.switches)
        if (!switches.emplace(s.ref, &s).second) conflicts.insert(s.ref);
    for (const auto& other : check.states) {
        for (const auto& s : other.switches) {
            if (declared.count(s.ref)) conflicts.insert(s.ref);
            all_states[s.ref].insert(s.pairs.begin(), s.pairs.end());
        }
    }

    std::set<std::string> on_board;
    for (std::size_t i = 0; i < graph.parts.size(); ++i) {
        const Part& part = graph.parts[i];
        const std::string& ref = part.footprint->reference;
        const int index = static_cast<int>(i);
        on_board.insert(ref);
        const auto spec = declared.find(ref);
        const auto sw = switches.find(ref);
        const auto mapped = all_states.find(ref);
        const bool known = spec != declared.end() || mapped != all_states.end();
        if (part.footprint->dnp) {
            if (known) notes.insert(ref + " is not fitted. The check gives it no internal path.");
            continue;
        }

        const auto join_all = [&](const std::vector<int>& nodes, bool certain) {
            for (std::size_t k = 1; k < nodes.size(); ++k) add_link(links, nodes.front(), nodes[k], certain, index);
        };
        for (const auto& [number, nodes] : part.pads) join_all(nodes, part.same_numbers_joined && !known);
        for (const auto& group : part.jumper_groups) {
            std::vector<int> nodes;
            for (const auto& number : group)
                if (const auto it = part.pads.find(number); it != part.pads.end())
                    nodes.insert(nodes.end(), it->second.begin(), it->second.end());
            join_all(nodes, !known);
        }

        const auto usable = [&](const auto& pairs) {
            return !pairs.empty() && std::all_of(pairs.begin(), pairs.end(), [&](const ProtectionPadPair& p) {
                return part.pads.count(p.first) && part.pads.count(p.second);
            });
        };
        const auto join_pairs = [&](const auto& pairs, bool certain) {
            for (const auto& p : pairs)
                for (const int a : part.pads.at(p.first))
                    for (const int b : part.pads.at(p.second))
                        if (a != b) add_link(links, a, b, certain, index);
        };
        std::string problem;
        if (!known) {
            if (endpoint_refs.count(ref)) {
                notes.insert(ref + " has no entry in parts. The check assumes no internal path between its pads.");
                continue;
            }
        } else if (!part.unique_ref) {
            problem = "More than one part has the reference " + ref + ".";
        } else if (conflicts.count(ref)) {
            problem = ref + " has more than one entry.";
        } else if (mapped != all_states.end()) {
            const bool here = sw != switches.end();
            if (!usable(mapped->second) || (here && sw->second->pairs.empty())) {
                problem = "The pin map of switch " + ref + " is not complete.";
            } else {
                // A pair that only a different state gives can be open or closed in this state.
                std::set<ProtectionPadPair> uncertain = mapped->second;
                if (here) {
                    for (const auto& p : sw->second->pairs) uncertain.erase(p);
                    if (!fault) join_pairs(sw->second->pairs, true);
                }
                join_pairs(uncertain, false);
            }
        } else {
            const ProtectionPartSpec& p = *spec->second;
            const bool shunt = p.kind == "shunt";
            const bool no_path = p.pairs.empty() && (shunt || p.kind == "isolated");
            if (usable(p.pairs) && (shunt || p.kind == "series")) join_pairs(p.pairs, true);
            else if (!no_path) problem = "The pin map of part " + ref + " is not complete.";
        }
        if (known && problem.empty()) continue;
        if (known) notes.insert(problem);
        for (const int n : part.nodes) add_link(links, graph.hub(index), n, false, index);
    }
    const auto report_missing = [&](const auto& entries) {
        for (const auto& [ref, entry] : entries)
            if (!on_board.count(ref)) notes.insert("The board has no part " + ref + ".");
    };
    report_missing(declared);
    report_missing(switches);
    return links;
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

// Find the paths with the smallest number of possible links, then the smallest number of links.
std::vector<Reach> search(const BoardGraph& graph, const Links& links, const std::vector<int>& from) {
    return detail::search_copper_graph(graph, links, from);
}

std::vector<ProtectionPathStep> read_path(const BoardGraph& graph, const std::vector<Reach>& reach, int to) {
    return detail::read_copper_path(graph, reach, to);
}

std::string possible_path_reason(const BoardGraph& graph, const std::vector<Reach>& reach, int to) {
    std::set<std::string> parts;
    std::set<std::string> zones;
    bool shape = false;
    for (int at = to; at >= 0; at = reach[static_cast<std::size_t>(at)].previous) {
        const Reach& r = reach[static_cast<std::size_t>(at)];
        if (r.edge.certain) continue;
        if (r.edge.part >= 0) {
            parts.insert(graph.parts[static_cast<std::size_t>(r.edge.part)].footprint->reference);
            continue;
        }
        const Node& a = graph.nodes[static_cast<std::size_t>(at)];
        const Node& b = graph.nodes[static_cast<std::size_t>(r.previous)];
        if (a.unfilled_zone || b.unfilled_zone) zones.insert(a.net);
        else shape = true;
    }
    const auto join = [](const std::set<std::string>& names) {
        std::string out;
        for (const auto& n : names) out += (out.empty() ? "" : ", ") + (n.empty() ? "a part without a reference" : n);
        return out;
    };
    std::string out = "A path is possible, but the data is not complete.";
    if (!parts.empty()) out += " Give the internal paths of: " + join(parts) + ".";
    if (!zones.empty()) out += " Fill the zones on these nets: " + join(zones) + ".";
    if (shape) out += " The exact shape of a copper object on the path is not known.";
    return out;
}

// ---------------------------------------------------------------------------
// One connector state
// ---------------------------------------------------------------------------

struct Pin {
    std::string ref;
    std::vector<int> nodes;
    std::string problem;
};

using Pins = std::map<std::string, Pin>;  // Key: the reference in the form "REF.PIN".

void find_pin(const BoardGraph& graph, const std::string& text, Pins& out) {
    std::string ref, number;
    if (!split_protection_pin(text, ref, number)) {
        out[text].problem = "'" + text + "' is not a pin reference.";
        return;
    }
    Pin& pin = out[ref + "." + number];
    pin.ref = ref;
    const auto part = std::find_if(graph.parts.begin(), graph.parts.end(),
                                   [&](const Part& p) { return p.footprint->reference == ref; });
    if (part == graph.parts.end()) pin.problem = "The board has no part " + ref + ".";
    else if (!part->unique_ref) pin.problem = "More than one part has the reference " + ref + ".";
    else if (const auto pads = part->pads.find(number); pads != part->pads.end()) pin.nodes = pads->second;
    else pin.problem = "The board has no copper pad " + ref + "." + number + ".";
}

Pins find_pins(const BoardGraph& graph, const std::vector<std::string>& texts) {
    Pins out;
    for (const auto& t : texts) find_pin(graph, t, out);
    return out;
}

// The pad of the pin with the best path. -1: no path.
int nearest_pad(const std::vector<Reach>& reach, const Pin& pin) {
    int best = -1;
    for (const int n : pin.nodes) {
        const Reach& r = reach[static_cast<std::size_t>(n)];
        if (r.possible < 0) continue;
        const Reach& b = reach[static_cast<std::size_t>(best < 0 ? n : best)];
        if (best < 0 || std::tie(r.possible, r.hops) < std::tie(b.possible, b.hops)) best = n;
    }
    return best;
}

ProtectionStatus worst_status(const std::vector<ProtectionStatus>& all) {
    const auto has = [&](ProtectionStatus s) { return std::find(all.begin(), all.end(), s) != all.end(); };
    if (has(ProtectionStatus::Fail)) return ProtectionStatus::Fail;
    if (all.empty() || has(ProtectionStatus::Unassessed)) return ProtectionStatus::Unassessed;
    return ProtectionStatus::Pass;
}

ProtectionStateReport audit_state(const BoardGraph& graph, const ProtectionCheckSpec& check,
                                  const ProtectionStateSpec& state) {
    using Kind = ProtectionFindingKind;
    ProtectionStateReport out;
    out.state = state.state;
    out.switches = state.switches;
    const Pins exposed = find_pins(graph, state.exposed);
    const Pins guarded = find_pins(graph, state.protected_pins);
    std::set<std::string> endpoint_refs;
    std::vector<int> exposed_nodes;
    for (const auto& [name, pin] : exposed) {
        out.exposed.push_back(name);
        endpoint_refs.insert(pin.ref);
        exposed_nodes.insert(exposed_nodes.end(), pin.nodes.begin(), pin.nodes.end());
    }
    for (const auto& [name, pin] : guarded) {
        out.protected_pins.push_back(name);
        endpoint_refs.insert(pin.ref);
    }

    std::set<std::string> notes;
    const Links normal = part_links(graph, check, state, endpoint_refs, false, notes);
    const Links fault = part_links(graph, check, state, endpoint_refs, true, notes);
    out.notes.assign(notes.begin(), notes.end());

    const auto touched = search(graph, Links(graph.size()), exposed_nodes);
    for (const auto& p : check.parts) {
        if (p.kind != "shunt") continue;
        for (const auto& part : graph.parts) {
            if (part.footprint->reference != p.ref || part.footprint->dnp) continue;
            if (std::any_of(part.nodes.begin(), part.nodes.end(),
                            [&](int n) { return touched[static_cast<std::size_t>(n)].possible == 0; }))
                out.shunts.push_back(p.ref);
        }
    }

    // Fill the result if a pin is not usable or a path exists. Return false if there is no path.
    const auto read_result = [&](ProtectionResult& r, const Pin& from, const Pin& to, const std::vector<Reach>& reach) {
        r.finding = Kind::Unassessed;
        r.reason = from.problem.empty() ? to.problem : from.problem;
        if (!r.reason.empty()) return true;
        const int pad = nearest_pad(reach, to);
        if (pad < 0) return false;
        r.path = read_path(graph, reach, pad);
        if (reach[static_cast<std::size_t>(pad)].possible == 0) r.status = ProtectionStatus::Pass;
        else r.reason = possible_path_reason(graph, reach, pad);
        return true;
    };

    std::map<std::string, std::vector<ProtectionStatus>> connected;
    std::map<std::string, std::vector<std::string>> required;
    for (const auto& [from, to] : state.required)
        required[find_pins(graph, {from}).begin()->first].push_back(to);
    for (const auto& [name, targets] : required) {
        const Pin from = find_pins(graph, {name}).begin()->second;
        const auto reach = search(graph, normal, from.nodes);
        for (const auto& [target, to] : find_pins(graph, targets)) {
            ProtectionResult r;
            r.from = name;
            r.to = target;
            if (!read_result(r, from, to, reach)) {
                r.status = ProtectionStatus::Fail;
                r.finding = Kind::OpenNormalPath;
                r.reason = "No copper or closed part path connects these pins in normal operation.";
            } else if (r.status == ProtectionStatus::Pass) {
                r.finding.reset();
                r.reason = "The normal path is closed.";
            }
            connected[name].push_back(r.status);
            out.connections.push_back(std::move(r));
        }
    }

    std::string bypass = "This path stays closed after the declared switch paths open.";
    if (state.switches.empty()) bypass += " This state has no series switch.";
    for (const auto& ref : out.shunts) bypass += " " + ref + " is a shunt clamp. It does not open the path.";
    for (const auto& [name, from] : exposed) {
        const auto reach = search(graph, fault, from.nodes);
        for (const auto& [target, to] : guarded) {
            ProtectionResult r;
            r.from = name;
            r.to = target;
            if (read_result(r, from, to, reach)) {
                if (r.status == ProtectionStatus::Pass) {
                    r.status = ProtectionStatus::Fail;
                    r.finding = Kind::BypassPath;
                    r.reason = bypass;
                }
            } else if (worst_status(connected[name]) == ProtectionStatus::Pass) {
                r.status = ProtectionStatus::Pass;
                r.finding.reset();
                r.reason = "No path stays closed after the declared switch paths open.";
            } else {
                // An open circuit always looks isolated. It must not give a pass.
                r.reason = connected[name].empty() ? "The state gives no required connection for " + name + "."
                                                   : "A required connection of " + name + " did not pass.";
            }
            out.isolation.push_back(std::move(r));
        }
    }
    std::vector<ProtectionStatus> all;
    for (const auto& r : out.connections) all.push_back(r.status);
    for (const auto& r : out.isolation) all.push_back(r.status);
    if (out.isolation.empty()) all.push_back(ProtectionStatus::Unassessed);
    out.status = worst_status(all);
    return out;
}

// Put the plan entries in one order.
template <typename T, typename Key>
void sort_by(std::vector<T>& items, Key key) {
    std::stable_sort(items.begin(), items.end(), [&](const T& a, const T& b) { return key(a) < key(b); });
}

void sort_pairs(std::vector<ProtectionPadPair>& pairs) {
    for (auto& p : pairs)
        if (p.second < p.first) std::swap(p.first, p.second);
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
}

ProtectionCheckSpec in_order(ProtectionCheckSpec check) {
    for (auto& p : check.parts) sort_pairs(p.pairs);
    sort_by(check.parts, [](const auto& p) { return std::tie(p.ref, p.kind, p.pairs, p.source); });
    for (auto& s : check.states) {
        for (auto& sw : s.switches) sort_pairs(sw.pairs);
        sort_by(s.switches, [](const auto& sw) { return std::tie(sw.ref, sw.pairs, sw.source); });
    }
    sort_by(check.states, [](const auto& s) { return std::tie(s.state); });
    return check;
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------

std::string json_escape(std::string_view s) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << '"';
    for (const char c : s) {
        const int code = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') os << '\\' << c;
        else if (code < 0x20) os << "\\u" << std::hex << std::setw(4) << std::setfill('0') << code << std::dec;
        else os << c;
    }
    os << '"';
    return os.str();
}

std::string html_escape(std::string_view s) {
    std::string out;
    for (const char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

std::string json_mm(double um) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(4) << static_cast<double>(std::llround(um * 10.0)) / 10000.0;
    return os.str();
}

template <typename T, typename Write>
void write_array(std::ostringstream& os, const std::vector<T>& items, Write write) {
    os << '[';
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) os << ',';
        write(items[i]);
    }
    os << ']';
}

void write_strings(std::ostringstream& os, const std::vector<std::string>& items) {
    write_array(os, items, [&](const std::string& s) { os << json_escape(s); });
}

void write_pairs(std::ostringstream& os, const std::vector<ProtectionPadPair>& pairs) {
    write_array(os, pairs, [&](const ProtectionPadPair& p) {
        os << '[' << json_escape(p.first) << ',' << json_escape(p.second) << ']';
    });
}

void write_results(std::ostringstream& os, const std::vector<ProtectionResult>& results) {
    write_array(os, results, [&](const ProtectionResult& r) {
        os << "{\"from\":" << json_escape(r.from) << ",\"to\":" << json_escape(r.to)
           << ",\"status\":" << json_escape(protection_status_text(r.status)) << ",\"code\":"
           << (r.finding ? json_escape(protection_finding_kind_name(*r.finding)) : "null")
           << ",\"reason\":" << json_escape(r.reason)
           << ",\"path_text\":" << json_escape(format_protection_path(r.path)) << ",\"path\":";
        write_array(os, r.path, [&](const ProtectionPathStep& s) {
            os << "{\"object\":" << json_escape(s.object) << ",\"pin\":" << json_escape(s.pin)
               << ",\"net\":" << json_escape(s.net) << ",\"layers\":" << json_escape(s.layers)
               << ",\"x_mm\":" << json_mm(s.pos_um.x) << ",\"y_mm\":" << json_mm(s.pos_um.y)
               << ",\"part\":" << json_escape(s.part) << ",\"certain\":" << (s.certain ? "true" : "false") << '}';
        });
        os << '}';
    });
}

}  // namespace

namespace detail {

const char* copper_object_text(CopperObjectType type) {
    switch (type) {
        case CopperObjectType::Pad: return "pad";
        case CopperObjectType::Track: return "track";
        case CopperObjectType::Arc: return "arc";
        case CopperObjectType::Via: return "via";
        case CopperObjectType::Zone: return "zone";
        case CopperObjectType::Graphic: break;
    }
    return "graphic";
}

void add_copper_link(CopperLinks& links, int a, int b, bool certain, int part) {
    links[static_cast<std::size_t>(a)].push_back({b, certain, part});
    links[static_cast<std::size_t>(b)].push_back({a, certain, part});
}

void find_copper_contacts(CopperGraph& graph) { find_contacts(graph); }

CopperGraph build_copper_graph(const KiCadPcb& pcb) { return GraphBuilder(pcb).build(); }

std::vector<CopperReach> search_copper_graph(const CopperGraph& graph, const CopperLinks& links,
                                             const std::vector<int>& from, const std::vector<bool>* blocked_nodes,
                                             const std::set<std::pair<int, int>>* blocked_contacts) {
    const std::size_t n_total = std::max(graph.size(), links.size());
    std::vector<CopperReach> reach(n_total);
    using Entry = std::tuple<int, int, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    for (const int n : from) {
        const auto idx = static_cast<std::size_t>(n);
        if (idx >= n_total) continue;
        if (blocked_nodes && idx < blocked_nodes->size() && (*blocked_nodes)[idx]) continue;
        if (reach[idx].possible == 0) continue;
        reach[idx].possible = 0;
        queue.emplace(0, 0, n);
    }
    while (!queue.empty()) {
        const auto [possible, hops, at] = queue.top();
        queue.pop();
        const auto i = static_cast<std::size_t>(at);
        if (reach[i].possible != possible || reach[i].hops != hops) continue;
        const auto relax = [&](const std::vector<CopperEdge>& edges, bool is_contact) {
            for (const CopperEdge& e : edges) {
                const auto to_idx = static_cast<std::size_t>(e.to);
                if (to_idx >= n_total) continue;
                if (blocked_nodes && to_idx < blocked_nodes->size() && (*blocked_nodes)[to_idx]) continue;
                if (is_contact && blocked_contacts && blocked_contacts->count(std::minmax(at, e.to))) continue;
                // The two links of a hub are one internal path.
                const int p = possible + (e.certain || graph.is_hub(at) ? 0 : 1);
                const int h = hops + 1;
                CopperReach& next = reach[to_idx];
                if (next.possible >= 0 && std::tie(next.possible, next.hops) <= std::tie(p, h)) continue;
                next = {p, h, at, e};
                queue.emplace(p, h, e.to);
            }
        };
        if (i < graph.contacts.size()) relax(graph.contacts[i], true);
        if (i < links.size()) relax(links[i], false);
    }
    return reach;
}

std::string copper_layer_text(const CopperGraph& graph, CopperLayerMask layers) {
    std::string out;
    for (std::size_t i = 0; i < graph.layer_names.size() && i < 64; ++i)
        if (layers & (CopperLayerMask{1} << i)) out += (out.empty() ? "" : ",") + graph.layer_names[i];
    return out;
}

std::vector<ProtectionPathStep> read_copper_path(const CopperGraph& graph, const std::vector<CopperReach>& reach,
                                                 int to) {
    std::vector<ProtectionPathStep> out;
    for (int at = to; at >= 0; at = reach[static_cast<std::size_t>(at)].previous) {
        if (graph.is_hub(at)) continue;
        const CopperNode& n = graph.nodes[static_cast<std::size_t>(at)];
        const CopperEdge& edge = reach[static_cast<std::size_t>(at)].edge;
        ProtectionPathStep step;
        step.object = copper_object_text(n.type);
        if (!n.pad.empty()) step.pin = n.ref + "." + n.pad;
        step.net = n.net;
        step.layers = copper_layer_text(graph, n.layers);
        step.pos_um = n.pos;
        if (edge.part >= 0 && static_cast<std::size_t>(edge.part) < graph.parts.size())
            step.part = graph.parts[static_cast<std::size_t>(edge.part)].footprint->reference;
        step.certain = edge.certain;
        out.push_back(std::move(step));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

}  // namespace detail

bool detail::copper_graphic_shapes(const KiCadSExpr& item, const KiCadFootprint* fp, std::vector<Shape>& shapes) {
    const Frame frame = fp ? Frame{fp->position_um, fp->rotation_deg} : Frame{};
    detail::CopperNode graphic;
    if (!add_exact_graphic(graphic, item, frame, 1)) return false;
    bool exact = true;
    for (auto& piece : graphic.copper) {
        exact = exact && piece.certain;
        shapes.push_back(std::move(piece.shape));
    }
    return exact;
}

// ---------------------------------------------------------------------------
// Public functions
// ---------------------------------------------------------------------------

bool split_protection_pin(std::string_view text, std::string& ref, std::string& pin) {
    const auto trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
        return std::string(s);
    };
    std::size_t pos = text.find('.');
    if (pos == std::string_view::npos) pos = text.find(':');
    if (pos == std::string_view::npos) pos = text.rfind('-');
    if (pos == std::string_view::npos) return false;
    ref = trim(text.substr(0, pos));
    pin = trim(text.substr(pos + 1));
    return !ref.empty() && !pin.empty();
}

const char* protection_status_text(ProtectionStatus status) {
    switch (status) {
        case ProtectionStatus::Pass: return "pass";
        case ProtectionStatus::Fail: return "fail";
        case ProtectionStatus::Unassessed: break;
    }
    return "unassessed";
}

const char* protection_finding_kind_name(ProtectionFindingKind kind) {
    switch (kind) {
        case ProtectionFindingKind::BypassPath: return "protection_bypass_path";
        case ProtectionFindingKind::OpenNormalPath: return "protection_open_normal_path";
        case ProtectionFindingKind::Unassessed: break;
    }
    return "protection_unassessed";
}

std::vector<ProtectionCheckReport> audit_protection_checks(const KiCadPcb& pcb,
                                                           const std::vector<ProtectionCheckSpec>& specs) {
    std::vector<ProtectionCheckReport> out;
    if (specs.empty()) return out;
    const BoardGraph graph = GraphBuilder(pcb).build();
    for (const auto& spec : specs) {
        const ProtectionCheckSpec check = in_order(spec);
        ProtectionCheckReport report;
        report.name = check.name;
        report.source = check.source;
        report.parts = check.parts;
        std::vector<ProtectionStatus> all;
        for (const auto& state : check.states) {
            report.states.push_back(audit_state(graph, check, state));
            all.push_back(report.states.back().status);
        }
        report.status = worst_status(all);
        out.push_back(std::move(report));
    }
    sort_by(out, [](const auto& r) { return std::tie(r.name); });
    return out;
}

std::size_t count_protection_results(const std::vector<ProtectionCheckReport>& reports, ProtectionStatus status) {
    std::size_t n = 0;
    for (const auto& report : reports)
        for (const auto& state : report.states)
            for (const auto* results : {&state.connections, &state.isolation})
                for (const auto& r : *results)
                    if (r.status == status) ++n;
    return n;
}

std::string format_protection_path(const std::vector<ProtectionPathStep>& path) {
    std::string out;
    std::string last;
    bool certain = true;
    for (const auto& s : path) {
        certain = certain && s.certain;
        const std::string text = !s.pin.empty() ? s.pin : "[" + (s.net.empty() ? "no net" : s.net) + "]";
        if (text == last) continue;
        if (!out.empty()) out += certain ? " > " : " ?> ";
        out += text;
        last = text;
        certain = true;
    }
    return out;
}

std::string format_protection_checks_json(const std::vector<ProtectionCheckReport>& reports) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    write_array(os, reports, [&](const ProtectionCheckReport& report) {
        os << "{\"name\":" << json_escape(report.name) << ",\"source\":" << json_escape(report.source)
           << ",\"status\":" << json_escape(protection_status_text(report.status))
           << ",\"scope\":\"connectivity only\",\"parts\":";
        write_array(os, report.parts, [&](const ProtectionPartSpec& p) {
            os << "{\"ref\":" << json_escape(p.ref) << ",\"kind\":" << json_escape(p.kind) << ",\"pairs\":";
            write_pairs(os, p.pairs);
            os << ",\"source\":" << json_escape(p.source) << '}';
        });
        os << ",\"states\":";
        write_array(os, report.states, [&](const ProtectionStateReport& s) {
            os << "{\"state\":" << json_escape(s.state)
               << ",\"status\":" << json_escape(protection_status_text(s.status)) << ",\"exposed\":";
            write_strings(os, s.exposed);
            os << ",\"protected\":";
            write_strings(os, s.protected_pins);
            os << ",\"switches\":";
            write_array(os, s.switches, [&](const ProtectionSwitchSpec& sw) {
                os << "{\"ref\":" << json_escape(sw.ref) << ",\"pairs\":";
                write_pairs(os, sw.pairs);
                os << ",\"source\":" << json_escape(sw.source) << '}';
            });
            os << ",\"shunts\":";
            write_strings(os, s.shunts);
            os << ",\"notes\":";
            write_strings(os, s.notes);
            os << ",\"connections\":";
            write_results(os, s.connections);
            os << ",\"isolation\":";
            write_results(os, s.isolation);
            os << '}';
        });
        os << '}';
    });
    return os.str();
}

std::string render_protection_checks_html(const std::vector<ProtectionCheckReport>& reports) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "<p>These results show connectivity only. They do not show the trip time, the voltage limit or damage.</p>\n";
    const auto entry = [&](const std::string& name, const std::vector<ProtectionPadPair>& pairs,
                           const std::string& source) {
        os << "<p>" << html_escape(name);
        for (std::size_t i = 0; i < pairs.size(); ++i)
            os << (i ? ", " : " pads ") << html_escape(pairs[i].first + "-" + pairs[i].second);
        os << ". Source: " << html_escape(source) << "</p>\n";
    };
    for (const auto& report : reports) {
        os << "<h3><code>" << html_escape(report.name) << "</code> &mdash; " << protection_status_text(report.status)
           << "</h3>\n<p>Source: " << html_escape(report.source) << "</p>\n";
        for (const auto& p : report.parts) entry("Part " + p.ref + " (" + p.kind + ")", p.pairs, p.source);
        for (const auto& s : report.states) {
            os << "<h4>State <code>" << html_escape(s.state) << "</code> &mdash; " << protection_status_text(s.status)
               << "</h4>\n";
            for (const auto& sw : s.switches) entry("Switch " + sw.ref, sw.pairs, sw.source);
            for (const auto& note : s.notes) os << "<p>" << html_escape(note) << "</p>\n";
            os << "<table><thead><tr><th>Check</th><th>From</th><th>To</th><th>Result</th><th>Code</th>"
               << "<th>Reason</th><th>Path</th></tr></thead><tbody>\n";
            const auto rows = [&](const char* label, const std::vector<ProtectionResult>& results) {
                for (const auto& r : results)
                    os << "<tr><td>" << label << "</td><td><code>" << html_escape(r.from) << "</code></td><td><code>"
                       << html_escape(r.to) << "</code></td><td>" << protection_status_text(r.status) << "</td><td>"
                       << (r.finding ? protection_finding_kind_name(*r.finding) : "") << "</td><td>"
                       << html_escape(r.reason) << "</td><td>" << html_escape(format_protection_path(r.path))
                       << "</td></tr>\n";
            };
            rows("Normal connection", s.connections);
            rows("Isolation", s.isolation);
            os << "</tbody></table>\n";
        }
    }
    return os.str();
}

}  // namespace kr
