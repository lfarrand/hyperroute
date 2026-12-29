// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 329: the track width, copper spacing, via ring and edge distance of a .kicad_pcb file
// against the fabrication profile.
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "board_shapes.hpp"
#include "obstacles.hpp"

namespace kr::detail {

namespace {

constexpr double kLimitEpsUm = 1e-4;
constexpr double kIndexBucketUm = 1000.0;

// One track, arc, pad, via or filled polygon.
struct CopperObject {
    std::string label;
    int net = -1;  // -1: no net. Such copper is foreign to all other copper.
    int footprint = -1;
    std::string pad_number;
    bool unconnected = false;                    // KiCad gives each unconnected pad its own net name
    std::vector<std::size_t> ties;               // net tie groups that contain the pad
    const std::vector<Vec2>* fill = nullptr;     // outline of a filled polygon
    Vec2 anchor;                                 // a point in the copper
    Box box;
    const ExactPadGeom* pad_geometry = nullptr;
};

// A part of an object on one layer. A filled polygon has one piece for each edge of its outline.
struct CopperPiece {
    std::size_t object = 0;
    Shape shape;
    const KiCadArc* arc = nullptr;  // Use the exact arc, not the shape.
    Box box;
};

struct TieGroup {
    int footprint = -1;
    std::set<std::string> pads;
    std::set<int> nets;
};

struct Hit {
    double gap = std::numeric_limits<double>::infinity();
    std::size_t layer = 0;
    Vec2 at;
    auto key() const { return std::tie(gap, layer, at.x, at.y); }
};

// The largest gap between two line ends that KiCad 10.0.9 accepts in a board outline.
constexpr double kOutlineJoinUm = 10.0;

struct Contours {
    std::vector<Box> closed;
    std::vector<Box> broken;  // with a free end or a branch
    std::vector<std::size_t> closed_edges;
    std::vector<BoardEdge> joins;

    // Each box is in the box of one closed contour. If not, its contour can be the outline of the board.
    // An empty box is in no other box.
    bool enclose(const std::vector<Box>& boxes) const {
        return std::all_of(boxes.begin(), boxes.end(), [&](const Box& box) {
            return std::any_of(closed.begin(), closed.end(), [&](const Box& other) {
                const Box outer = other.inflated(kOutlineJoinUm);
                return outer.contains(Vec2{box.x0, box.y0}) && outer.contains(Vec2{box.x1, box.y1});
            });
        });
    }
};

// Find the connected contours of the board edges. Line ends join at nanometer resolution, and then the
// nearest free ends join up to kOutlineJoinUm. `boxes` has the box of each edge, with the curve of an arc.
Contours find_contours(const std::vector<BoardEdge>& edges, const std::vector<Box>& boxes) {
    struct Node {
        Vec2 at;
        int ends = 0;
        std::size_t edge = 0, parent = 0;
    };
    std::vector<Node> nodes;
    std::map<std::pair<double, double>, std::size_t> ids;
    std::vector<std::size_t> edge_nodes;
    const auto root = [&](std::size_t i) {
        while (nodes[i].parent != i) i = nodes[i].parent = nodes[nodes[i].parent].parent;
        return i;
    };
    const auto join = [&](std::size_t a, std::size_t b) {
        ++nodes[a].ends;
        ++nodes[b].ends;
        nodes[root(a)].parent = root(b);
    };
    for (std::size_t i = 0; i < edges.size(); ++i) {
        std::array<std::size_t, 2> id{};
        for (std::size_t k = 0; k < 2; ++k) {
            const Vec2 p = k == 0 ? edges[i].a : edges[i].b;
            id[k] = ids.try_emplace({std::round(p.x * 1000), std::round(p.y * 1000)}, nodes.size()).first->second;
            if (id[k] == nodes.size()) nodes.push_back({p, 0, i, id[k]});
        }
        edge_nodes.push_back(id[0]);
        // A line without a length changes no contour.
        if (id[0] != id[1] || edges[i].mid) join(id[0], id[1]);
    }
    std::vector<std::size_t> free_ends;
    for (const auto& [key, id] : ids)
        if (nodes[id].ends == 1) free_ends.push_back(id);
    std::vector<std::tuple<double, std::size_t, std::size_t>> pairs;  // positions in free_ends, which has the order of x
    for (std::size_t i = 0; i < free_ends.size(); ++i) {
        for (std::size_t j = i + 1; j < free_ends.size(); ++j) {
            const Node &a = nodes[free_ends[i]], &b = nodes[free_ends[j]];
            if (b.at.x - a.at.x > kOutlineJoinUm + 0.001) break;
            const double d = norm(b.at - a.at);
            if (a.edge != b.edge && d <= kOutlineJoinUm + kLimitEpsUm) pairs.push_back({d, i, j});
        }
    }
    std::sort(pairs.begin(), pairs.end());
    std::vector<std::pair<std::size_t, std::size_t>> joins;
    for (const auto& [d, i, j] : pairs) {
        const auto a = free_ends[i], b = free_ends[j];
        if (nodes[a].ends != 1 || nodes[b].ends != 1) continue;
        join(a, b);
        joins.emplace_back(a, b);
    }
    struct Contour {
        bool closed = true;  // each end joins one other end
        Box box;
    };
    std::map<std::size_t, Contour> contours;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].ends == 0) continue;
        const bool good = nodes[i].ends == 2;
        auto& contour = contours[root(i)];
        contour.closed = contour.closed && good;
    }
    Contours out;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto it = contours.find(root(edge_nodes[i]));
        if (it == contours.end()) continue;
        it->second.box.add(boxes[i]);
        if (it->second.closed) out.closed_edges.push_back(i);
    }
    for (const auto& [a, b] : joins)
        if (contours.at(root(a)).closed) out.joins.push_back({nodes[a].at, nodes[b].at, {}});
    for (const auto& [id, c] : contours) (c.closed ? out.closed : out.broken).push_back(c.box);
    return out;
}

// Split an arc at the vertical through p. A span to the right crosses the horizontal
// ray an odd number of times if its ends are on opposite sides of the ray.
bool crosses_ray(Vec2 p, const CopperPiece& edge) {
    const auto& box = edge.box;
    if (p.y < box.y0 || p.y > box.y1 || p.x > box.x1) return false;
    const Vec2 a = edge.shape.a, b = edge.shape.b;
    if (!edge.arc)
        return (a.y > p.y) != (b.y > p.y) && a.x + (b.x - a.x) * (p.y - a.y) / (b.y - a.y) > p.x;
    if (p.x < box.x0) return (a.y > p.y) != (b.y > p.y);
    std::vector<double> cuts{0, 1};
    edge.arc->edge_intersections({p.x, box.y0 - 1}, {p.x, box.y1 + 1}, cuts);
    std::sort(cuts.begin(), cuts.end());
    bool odd = false;
    Vec2 start = a;
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        const Vec2 end = cuts[i] == 1 ? b : edge.arc->point_at(cuts[i]);
        if ((start.y > p.y) != (end.y > p.y) && edge.arc->point_at((cuts[i - 1] + cuts[i]) * 0.5).x > p.x)
            odd = !odd;
        start = end;
    }
    return odd;
}

// Use a point strictly inside the pad. A vertex can be on Edge.Cuts and the center
// of a concave polygon can be outside it. Take the first span below the top vertices.
Vec2 pad_probe(const Shape& s, const Box& box) {
    if (s.kind != Shape::Kind::Polygon) return s.a;
    double next = box.y1;
    for (Vec2 v : s.pts)
        if (v.y > box.y0 + kZeroGap) next = std::min(next, v.y);
    const double y = (box.y0 + next) * 0.5;
    std::vector<double> xs;
    for (std::size_t i = 0; i < s.pts.size(); ++i) {
        const Vec2 a = s.pts[i], b = s.pts[(i + 1) % s.pts.size()];
        if ((a.y > y) != (b.y > y)) xs.push_back(a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y));
    }
    std::sort(xs.begin(), xs.end());
    return xs.size() >= 2 ? Vec2{(xs[0] + xs[1]) * 0.5, y} : s.pts.front();
}

// Contact with the rim is allowed for a connect pad. Only an edge in the interior
// cuts the pad. This also finds a cutout wholly under the pad.
bool cuts_pad(const CopperPiece& edge, const Shape& s) {
    const Vec2 a = edge.shape.a, b = edge.shape.b;
    std::vector<double> cuts;
    if (s.kind != Shape::Kind::Polygon) {
        const Vec2 end = s.kind == Shape::Kind::Circle ? s.a : s.b;
        const double d = edge.arc ? edge.arc->edge_intersections(s.a, end, cuts) : dist_segment_segment(a, b, s.a, end);
        return d < s.r - kZeroGap;
    }
    cuts = {0, 1};
    if (edge.arc) {
        for (std::size_t i = 0; i < s.pts.size(); ++i)
            edge.arc->edge_intersections(s.pts[i], s.pts[(i + 1) % s.pts.size()], cuts);
    } else {
        split_round_boundary(a, b, s, cuts);
    }
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        const double t = (cuts[i - 1] + cuts[i]) * 0.5;
        const Vec2 p = edge.arc ? edge.arc->point_at(t) : a + (b - a) * t;
        if (point_in_polygon(p, s.pts) && dist_point_polyline_closed(p, s.pts) > kZeroGap) return true;
    }
    return false;
}

double piece_gap(const CopperPiece& a, const CopperPiece& b) {
    if (a.arc && b.arc) return std::max(0.0, a.arc->arc_distance_um(*b.arc) - 0.5 * (a.arc->width_um + b.arc->width_um));
    if (a.arc) return arc_shape_gap(*a.arc, b.shape);
    if (b.arc) return arc_shape_gap(*b.arc, a.shape);
    return dist_shape_shape(a.shape, b.shape);
}

using Line = std::pair<Vec2, Vec2>;

std::vector<Line> center_lines(const CopperPiece& p) {
    std::vector<Line> out;
    if (p.arc) {
        for (const auto& c : p.arc->chords()) out.push_back({c.start_um, c.end_um});
    } else if (p.shape.kind == Shape::Kind::Polygon) {
        for (std::size_t i = 0; i < p.shape.pts.size(); ++i)
            out.push_back({p.shape.pts[i], p.shape.pts[(i + 1) % p.shape.pts.size()]});
    } else {
        out.push_back({p.shape.a, p.shape.kind == Shape::Kind::Circle ? p.shape.a : p.shape.b});
    }
    return out;
}

// The middle of the gap, for the position of a finding.
Vec2 gap_position(const CopperPiece& a, const CopperPiece& b) {
    const auto on = [](Vec2 p, const Line& s) {
        const Vec2 d = s.second - s.first;
        const double l2 = dot(d, d);
        return l2 > 0.0 ? s.first + d * std::clamp(dot(p - s.first, d) / l2, 0.0, 1.0) : s.first;
    };
    const auto lines_b = center_lines(b);
    double best = std::numeric_limits<double>::infinity();
    Vec2 pa, pb;
    for (const auto& s : center_lines(a)) {
        for (const auto& t : lines_b) {
            const std::array<Line, 4> ends = {{{s.first, on(s.first, t)}, {s.second, on(s.second, t)},
                                               {on(t.first, s), t.first}, {on(t.second, s), t.second}}};
            for (const auto& [p, q] : ends) {
                const double d = norm(p - q);
                if (d < best) std::tie(best, pa, pb) = std::tie(d, p, q);
            }
        }
    }
    if (best <= 0.0) return pa;
    const auto radius = [](const CopperPiece& p) {
        return p.arc ? 0.5 * p.arc->width_um : p.shape.kind == Shape::Kind::Polygon ? 0.0 : p.shape.r;
    };
    return pa + (pb - pa) * std::clamp(0.5 * (best + radius(a) - radius(b)) / best, 0.0, 1.0);
}

}  // namespace

std::vector<Vec2> trace_gap_probes(const KiCadSegment& a, const KiCadArc* arc_a,
                                   const KiCadSegment& b, const KiCadArc* arc_b) {
    // On parallel tracks a join at one end or a pad at the middle
    // can cover only part of the gap. Check both ends and the middle.
    const Vec2 axis = a.end_um - a.start_um;
    const double length2 = dot(axis, axis);
    if (!arc_a && !arc_b && length2 > 0 && cross(axis, b.end_um - b.start_um) == 0) {
        const double x = dot(b.start_um - a.start_um, axis);
        const double y = dot(b.end_um - a.start_um, axis);
        const double lo = std::max(0.0, std::min(x, y));
        const double hi = std::min(length2, std::max(x, y));
        if (hi > lo) {
            const Vec2 across = b.start_um - a.start_um - axis * (x / length2);
            const double d = norm(across);
            if (d > 0) {
                const Vec2 base = a.start_um + across * (0.5 + (a.width_um - b.width_um) * 0.25 / d);
                const Vec2 first = base + axis * (lo / length2);
                const Vec2 last = base + axis * (hi / length2);
                return {first, (first + last) * 0.5, last};
            }
        }
    }
    auto piece = [](const KiCadSegment& t, const KiCadArc* arc) {
        return CopperPiece{0, Shape::capsule(t.start_um, t.end_um, t.width_um * 0.5), arc, {}};
    };
    return {gap_position(piece(a, arc_a), piece(b, arc_b))};
}

bool on_copper_layer(const KiCadSExpr& node) {
    const auto is_copper = [](std::string_view name) { return name.ends_with(".Cu"); };
    if (const auto* layer = node.find("layer"); layer && layer->size() > 1) return is_copper(layer->atom_at(1));
    if (const auto* layers = node.find("layers")) {
        for (std::size_t i = 1; i < layers->size(); ++i)
            if (is_copper(layers->atom_at(i))) return true;
    }
    return false;
}

namespace {

// Copper that is not a track, an arc, a via, a pad or a zone.
int count_copper_graphics(const KiCadSExpr& root, std::vector<const KiCadSExpr*>* drawings) {
    static const std::set<std::string, std::less<>> known = {"segment", "arc", "via", "zone", "pad"};
    int count = 0;
    for (const auto& node : root.items) {
        if (!node.is_list || known.contains(node.head())) continue;
        if (node.head() == "footprint" || node.head() == "module") {
            count += count_copper_graphics(node, drawings);
            continue;
        }
        if (on_copper_layer(node)) ++count;
        if (drawings && (node.head().starts_with("gr_") || node.head().starts_with("fp_")))
            drawings->push_back(&node);
    }
    return count;
}

bool node_yes(const KiCadSExpr* node) { return node && (node->size() < 2 || node->atom_at(1) == "yes"); }

// Use only net numbers declared in the file. The reader also assigns synthetic IDs.
std::map<std::string, std::string> declared_net_names(const KiCadSExpr& root) {
    std::map<std::string, std::string> names;
    for (const auto* n : root.find_all("net")) {
        if (n->size() != 3 || n->items[1].is_list || n->items[1].quoted || n->items[2].is_list) continue;
        const auto& id = n->atom_at(1);
        if (id.empty() || id.front() == '0' || id.find_first_not_of("0123456789") != std::string::npos) continue;
        auto [it, added] = names.try_emplace(id, n->atom_at(2));
        if (!added && it->second != n->atom_at(2)) it->second.clear();
    }
    return names;
}

std::string graphic_net_name(const KiCadSExpr& drawing, const std::map<std::string, std::string>& names) {
    const auto refs = drawing.find_all("net");
    if (refs.size() != 1) return {};
    const auto& n = *refs.front();
    if (n.size() < 2 || n.size() > 3 || n.items[1].is_list) return {};
    // A quoted KiCad 10 name can consist entirely of digits.
    if (n.items[1].quoted) return n.size() == 2 ? n.atom_at(1) : std::string{};
    const auto it = names.find(n.atom_at(1));
    if (it == names.end() || (n.size() == 3 && (n.items[2].is_list || n.atom_at(2) != it->second))) return {};
    return it->second;
}

class CopperLimits {
public:
    CopperLimits(const KiCadPcb& pcb, const FabCapabilityProfile& profile, FabProfileAuditReport& report)
        : pcb_(pcb), profile_(profile), report_(report) {}

    void run() {
        if (!report_.copper_mismatch) check_widths();
        check_via_rings();
        const bool spacing = !report_.copper_mismatch && profile_.min_copper_spacing_um > 0.0;
        const auto edge_limit = profile_.min_copper_to_routed_edge_um;
        if (!spacing && !report_.copper_mismatch) no_value("min_copper_spacing");
        if (!edge_limit) no_value("min_copper_to_routed_edge");
        const bool hdi = spacing && profile_.id == "jlcpcb_8l_hdi";
        const bool check_drawings = !profile_.is_user_supplied() && (hdi || profile_.id == "oshpark_4l");
        std::vector<const KiCadSExpr*> drawings;
        if (spacing || edge_limit) {
            collect();
            graphics_ = count_copper_graphics(pcb_.root, check_drawings ? &drawings : nullptr);
        }
        if (spacing) check_spacing(profile_.min_copper_spacing_um);
        if (check_drawings) check_graphics(drawings, hdi);
        if (edge_limit) check_edges(*edge_limit);
        if (profile_.min_copper_to_vcut_edge_um) {
            skip("min_copper_to_vcut_edge", false, 0,
                 "The board file does not identify V-cut edges. The audit uses the routed edge limit for each edge");
        } else {
            no_value("min_copper_to_vcut_edge");
        }
    }

private:
    void skip(const char* limit, bool partial, int count, std::string reason) {
        report_.limits_not_checked.push_back({limit, partial, count, std::move(reason)});
    }
    void no_value(const char* limit) { skip(limit, false, 0, "The profile gives no value"); }
    // The object types that both copper checks leave out.
    void skip_copper(const char* limit) {
        const auto add = [&](int count, const char* reason) {
            if (count > 0) skip(limit, true, count, reason);
        };
        add(graphics_, "Copper graphics and text are not checked");
        add(unfilled_zones_, "Zones without a saved fill are not checked");
        add(unverified_pads_, "Pads with an unsupported shape are checked only in part");
        add(padstacks_, "Pads and vias with a different shape on each layer are not checked");
        add(removable_lands_, "Pads and vias whose unused lands KiCad removes are checked only on the layers that keep them");
    }

    FabLimitFinding& add(FabFindingCode code, const std::string& layer, Vec2 at, double measured, double limit,
                         std::string subject, const char* message) {
        FabLimitFinding f;
        f.code = fab_finding_code_name(code);
        f.layer = layer;
        f.x_um = at.x;
        f.y_um = at.y;
        f.measured_um = std::max(0.0, measured);
        f.limit_um = limit;
        f.subject = std::move(subject);
        f.message = message;
        return report_.hard_limit_findings.emplace_back(std::move(f));
    }

    void check_widths() {
        const double limit = profile_.min_track_width_um;
        if (!(limit > 0.0)) return no_value("min_track_width");
        const auto check = [&](const KiCadSegment& s, Vec2 at, const char* kind, const char* message) {
            ++report_.track_widths_checked;
            if (s.width_um < limit - kLimitEpsUm)
                add(FabFindingCode::BelowMinTrackWidth, s.layer, at, s.width_um, limit, kind + s.net_name, message);
        };
        for (const auto& s : pcb_.segments)
            check(s, (s.start_um + s.end_um) * 0.5, "track:", "The width of this track segment is below the profile limit");
        for (const auto& a : pcb_.arcs)
            check(a, a.mid_um, "arc:", "The width of this track arc is below the profile limit");
        if (report_.track_widths_checked > 0 && !profile_.is_user_supplied() && profile_.id == "jlcpcb_8l_hdi" &&
            !profile_.limit_confirmed("min_track_width"))
            report_.unverified_board_limits.emplace_back("min_track_width");
        int fills = 0;
        for (const auto& z : pcb_.zones) fills += static_cast<int>(z.is_keepout ? 0 : z.filled_polygons.size());
        if (fills > 0) skip("min_track_width", true, fills, "The copper width in zones and teardrops is not measured");
    }

    void check_via_rings() {
        if (!profile_.min_via_annular_ring_um) return no_value("min_via_annular_ring");
        if (!profile_.has_ring_and_drill_limits(static_cast<int>(pcb_.copper_layer_names().size())))
            return skip("min_via_annular_ring", false, report_.via_holes_checked, kNoRingLimit);
        const double limit = *profile_.min_via_annular_ring_um;
        int padstacks = 0;
        for (const auto& v : pcb_.vias) {
            if (!(v.drill_um > 0.0) || !(v.size_um > 0.0)) continue;
            if (!v.padstack_raw.empty()) ++padstacks;
            const double ring = 0.5 * (v.size_um - v.drill_um);
            if (ring < limit - kLimitEpsUm)
                add(FabFindingCode::BelowMinViaAnnularRing, v.span_layers.empty() ? "F.Cu" : v.span_layers.front(),
                    v.position_um, ring, limit, "via:" + v.net_name,
                    "The nominal copper ring of this via is below the profile limit")
                    .hole_class = "via";
        }
        if (padstacks > 0)
            skip("min_via_annular_ring", true, padstacks, "Only the main diameter of a via with a padstack is checked");
    }

    int net_id(const std::string& name) {
        if (name.empty()) return -1;
        return nets_.try_emplace(name, static_cast<int>(nets_.size())).first->second;
    }

    CopperObject& add_object(std::string label, const std::string& net) {
        auto& o = objects_.emplace_back();
        o.label = std::move(label);
        o.net = net_id(net);
        // The name without the sheet path. If there is no '/', npos + 1 is 0.
        o.unconnected = std::string_view(net).substr(net.rfind('/') + 1).starts_with("unconnected-(");
        return o;
    }
    // Add a piece of the last object.
    void add_piece(const std::string& layer, Shape shape, const KiCadArc* arc = nullptr) {
        CopperPiece p;
        p.object = objects_.size() - 1;
        if (arc) {
            for (const auto& c : arc->chords(true))
                p.box.add(Shape::capsule(c.start_um, c.end_um, 0.5 * c.width_um).bbox());
        } else {
            p.box = shape.bbox();
        }
        p.shape = std::move(shape);
        p.arc = arc;
        objects_.back().box.add(p.box);
        layers_[layer].push_back(std::move(p));
    }

    void collect() {
        for (const auto& s : pcb_.segments) {
            if (s.layer.empty() || !(s.width_um > 0.0)) continue;
            add_object("track:" + s.net_name, s.net_name).anchor = s.start_um;
            add_piece(s.layer, Shape::capsule(s.start_um, s.end_um, 0.5 * s.width_um));
        }
        for (const auto& a : pcb_.arcs) {
            if (a.layer.empty() || !(a.width_um > 0.0)) continue;
            add_object("arc:" + a.net_name, a.net_name).anchor = a.start_um;
            add_piece(a.layer, {}, &a);
        }
        collect_pads();
        const auto all_layers = pcb_.copper_layer_names();
        for (const auto& v : pcb_.vias) {
            if (!(v.size_um > 0.0)) continue;
            if (!v.padstack_raw.empty()) {
                ++padstacks_;
                continue;
            }
            if (v.remove_unused_layers) ++removable_lands_;
            add_object("via:" + v.net_name, v.net_name).anchor = v.position_um;
            const auto& span = v.span_layers.empty() ? all_layers : v.span_layers;
            for (const auto& layer : span) {
                if (v.remove_unused_layers && !(v.keep_end_layers && (layer == span.front() || layer == span.back())))
                    continue;
                add_piece(layer, Shape::circle(v.position_um, 0.5 * v.size_um));
            }
        }
        for (const auto& z : pcb_.zones) {
            if (z.is_keepout) continue;
            if (z.filled_polygons.empty()) ++unfilled_zones_;
            for (const auto& f : z.filled_polygons) {
                if (f.layer.empty() || f.pts_um.size() < 3) continue;
                const std::string& net = f.net_name.empty() ? z.net_name : f.net_name;
                auto& o = add_object("zone:" + net, net);
                o.fill = &f.pts_um;
                o.anchor = f.pts_um.front();
                for (std::size_t i = 0; i < f.pts_um.size(); ++i)
                    add_piece(f.layer, Shape::capsule(f.pts_um[i], f.pts_um[(i + 1) % f.pts_um.size()], 0.0));
            }
        }
    }

    // Graphics have no measured geometry here. Their layer and net can still make a check
    // necessary, even on a layer without a single measured object.
    void check_graphics(const std::vector<const KiCadSExpr*>& drawings, bool hdi) {
        const char* limit = hdi ? "min_copper_spacing" : "via_to_copper";
        const auto& pending = report_.unverified_board_limits;
        if (drawings.empty() || profile_.limit_confirmed(limit) ||
            std::find(pending.begin(), pending.end(), limit) != pending.end()) return;

        const auto declared = declared_net_names(pcb_.root);
        const auto copper = pcb_.copper_layer_names();
        std::map<std::string, int> graphic_nets;
        for (const auto* drawing : drawings) {
            const auto* layers = drawing->find("layer");
            if (!layers) layers = drawing->find("layers");
            if (!layers || node_yes(drawing->find("hide"))) continue;
            const int net = net_id(graphic_net_name(*drawing, declared));
            for (const auto& layer : copper) {
                const bool inner = layer != copper.front() && layer != copper.back();
                if (!hdi && !inner) continue;
                bool present = false;
                for (std::size_t i = 1; i < layers->size(); ++i) {
                    if (layers->items[i].is_list) continue;
                    const auto& name = layers->atom_at(i);
                    if (name == "*.Cu" || (name == "*In.Cu" && inner) || (name == "F&B.Cu" && !inner) ||
                        pcb_.canonical_copper_layer(-1, name) == layer) {
                        present = true;
                        break;
                    }
                }
                if (!present) continue;
                auto [it, added] = graphic_nets.try_emplace(layer, net);
                if (!added && (net < 0 || it->second != net)) {
                    if (hdi) {
                        report_.unverified_board_limits.emplace_back(limit);
                        return;
                    }
                    it->second = -1;  // No via can share a known net with every drawing on this layer.
                }
            }
        }
        for (const auto& [layer, net] : graphic_nets) {
            if (hdi) {
                const auto it = layers_.find(layer);
                if (it == layers_.end()) continue;
                CopperObject graphic;
                graphic.net = net;
                for (const auto& piece : it->second) {
                    const auto& other = objects_[piece.object];
                    if (net >= 0 && (other.net == net || tied(other, graphic))) continue;
                    report_.unverified_board_limits.emplace_back(limit);
                    return;
                }
            } else {
                for (const auto& via : pcb_.vias) {
                    if (!(via.drill_um > 0) || (net >= 0 && net_id(via.net_name) == net)) continue;
                    const auto& span = via.span_layers;
                    if (!span.empty() && std::find(span.begin(), span.end(), layer) == span.end()) continue;
                    report_.unverified_board_limits.emplace_back(limit);
                    return;
                }
            }
        }
    }

    void collect_pads() {
        pad_geometry_ = exact_pad_geometry(pcb_);
        for (std::size_t fi = 0; fi < pcb_.footprints.size(); ++fi) {
            const auto& fp = pcb_.footprints[fi];
            const KiCadSExpr* node = fp.top_level_index > 0 && fp.top_level_index < pcb_.root.size()
                                         ? &pcb_.root.items[fp.top_level_index] : nullptr;
            const auto pad_nodes = node ? node->find_all("pad") : std::vector<const KiCadSExpr*>{};
            const std::size_t first_tie = ties_.size();
            if (node) read_ties(*node, static_cast<int>(fi));
            for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
                const auto& pad = fp.pads[pi];
                auto& o = add_object(fp.reference + "-" + pad.pad_number, pad.net_name);
                const auto& exact = pad_geometry_.at(&pad);
                o.pad_geometry = &exact;
                // Containment also applies to pads without a copper land.
                if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
                const KiCadSExpr* pn = pi < pad_nodes.size() ? pad_nodes[pi] : nullptr;
                if (pn && pn->find("padstack")) {
                    ++padstacks_;
                    continue;
                }
                if (exact.unverified) ++unverified_pads_;
                const bool removable = pn && node_yes(pn->find("remove_unused_layers"));
                const bool keep_ends = pn && node_yes(pn->find("keep_end_layers"));
                if (removable) ++removable_lands_;
                o.footprint = static_cast<int>(fi);
                o.pad_number = pad.pad_number;
                o.anchor = exact.shapes.front().kind == Shape::Kind::Polygon ? exact.shapes.front().pts.front()
                                                                             : exact.shapes.front().a;
                for (std::size_t t = first_tie; t < ties_.size(); ++t) {
                    if (!ties_[t].pads.contains(pad.pad_number)) continue;
                    ties_[t].nets.insert(o.net);
                    o.ties.push_back(t);
                }
                for (const auto& layer : pad.copper_layers) {
                    if (removable && !(keep_ends && pcb_.is_outer_copper_layer(layer))) continue;
                    for (const auto& s : exact.shapes) add_piece(layer, s);
                }
            }
        }
    }

    void read_ties(const KiCadSExpr& footprint, int index) {
        const auto* groups = footprint.find("net_tie_pad_groups");
        if (!groups) return;
        for (std::size_t i = 1; i < groups->size(); ++i) {
            auto& tie = ties_.emplace_back();
            tie.footprint = index;
            std::string name;
            for (const char c : groups->atom_at(i) + ",") {
                if (c == ',') {
                    if (!name.empty()) tie.pads.insert(name);
                    name.clear();
                } else if (c != ' ') {
                    name.push_back(c);
                }
            }
        }
    }

    // True if a net tie connects the two objects on purpose.
    bool tied(const CopperObject& a, const CopperObject& b) const {
        const auto joins = [&](const CopperObject& pad, const CopperObject& other) {
            return std::any_of(pad.ties.begin(), pad.ties.end(), [&](std::size_t t) {
                if (other.footprint >= 0)
                    return other.footprint == ties_[t].footprint && ties_[t].pads.contains(other.pad_number);
                return other.net >= 0 && ties_[t].nets.contains(other.net);
            });
        };
        return joins(a, b) || joins(b, a);
    }

    bool foreign(std::size_t i, std::size_t j) const {
        const auto &a = objects_[i], &b = objects_[j];
        return i != j && (a.net < 0 || a.net != b.net) && !tied(a, b);
    }

    // As in KiCad, pads with the same number are one pad if their nets do not show a short. A pad without a
    // number is always a different pad.
    bool one_pad(std::size_t i, std::size_t j) const {
        const auto &a = objects_[i], &b = objects_[j];
        return a.footprint >= 0 && a.footprint == b.footprint && !a.pad_number.empty() && a.pad_number == b.pad_number &&
               (a.net < 0 || b.net < 0 || (a.unconnected && b.unconnected));
    }

    // The order of two objects does not depend on the order of the file.
    bool before(std::size_t i, std::size_t j) const {
        const auto key = [](const CopperObject& o) {
            return std::tie(o.label, o.box.x0, o.box.y0, o.box.x1, o.box.y1, o.anchor.x, o.anchor.y);
        };
        return key(objects_[i]) < key(objects_[j]);
    }

    // Without a layer list in the file, the layers that the copper names.
    std::vector<std::string> copper_layers() const {
        auto names = pcb_.copper_layer_names();
        if (names.empty())
            for (const auto& [name, pieces] : layers_) names.push_back(name);
        return names;
    }

    // The spatial index searches only within the borrowed limit. Determine whether the check
    // applies before that cutoff. A layer of one named net needs no pairwise search.
    bool has_spacing_pair(const std::vector<std::size_t>& objects) const {
        std::map<int, std::vector<std::size_t>> by_net;
        for (const auto i : objects) {
            const int net = objects_[i].net;
            for (const auto& [other, prior] : by_net) {
                if (net >= 0 && net == other) continue;
                for (const auto j : prior)
                    if (foreign(i, j) && !one_pad(i, j)) return true;
            }
            by_net[net].push_back(i);
        }
        return false;
    }

    void check_spacing(double limit) {
        bool need_pair = !profile_.is_user_supplied() && profile_.id == "jlcpcb_8l_hdi" &&
                         !profile_.limit_confirmed("min_copper_spacing");
        std::map<std::pair<std::size_t, std::size_t>, Hit> hits;
        std::set<std::pair<std::size_t, std::size_t>> one_pad_pairs;
        const auto record = [&](std::size_t i, std::size_t j, const Hit& hit) {
            if (one_pad(i, j)) {
                one_pad_pairs.insert(std::minmax(i, j));
                return;
            }
            auto& best = hits[before(j, i) ? std::pair{j, i} : std::pair{i, j}];
            if (hit.key() < best.key()) best = hit;
        };
        const auto names = copper_layers();
        std::vector<char> in_scope(objects_.size(), 0);
        for (std::size_t li = 0; li < names.size(); ++li) {
            const auto it = layers_.find(names[li]);
            if (it == layers_.end()) continue;
            const auto& pieces = it->second;
            std::vector<Box> boxes;
            boxes.reserve(pieces.size());
            std::vector<std::size_t> objects, fills;  // on this layer, each one time
            std::set<int> fill_nets;
            for (const auto& p : pieces) {
                boxes.push_back(p.box);
                if (!objects.empty() && objects.back() == p.object) continue;
                objects.push_back(p.object);
                in_scope[p.object] = 1;
                if (!objects_[p.object].fill) continue;
                fills.push_back(p.object);
                fill_nets.insert(objects_[p.object].net);
            }
            if (need_pair && has_spacing_pair(objects)) {
                report_.unverified_board_limits.emplace_back("min_copper_spacing");
                need_pair = false;
            }
            // Fills of one net need no comparison with each other. A fill without a net is always foreign.
            const bool compare_fills = fill_nets.size() > 1 || (fills.size() > 1 && fill_nets.contains(-1));
            SpatialIndex index;
            index.build(boxes, kIndexBucketUm);
            for (std::size_t i = 0; i < pieces.size(); ++i) {
                const auto& a = pieces[i];
                const bool a_fill = objects_[a.object].fill != nullptr;
                if (a_fill && !compare_fills) continue;
                index.query(a.box.inflated(limit), [&](int k) {
                    const auto j = static_cast<std::size_t>(k);
                    const auto& b = pieces[j];
                    const bool b_fill = objects_[b.object].fill != nullptr;
                    // Compare a pair one time: from the object that is not a fill, or from the first piece.
                    if (a_fill ? (!b_fill || j <= i) : (!b_fill && j <= i)) return;
                    if (!foreign(a.object, b.object)) return;
                    const bool swap = before(b.object, a.object);
                    const auto &p = swap ? b : a, &q = swap ? a : b;
                    const double gap = piece_gap(p, q);
                    if (gap < limit - kLimitEpsUm) record(a.object, b.object, {gap, li, gap_position(p, q)});
                });
            }
            // Copper fully in a foreign fill can be far from each edge of the fill.
            for (const std::size_t f : fills) {
                for (const std::size_t o : objects) {
                    if (objects_[o].fill && !compare_fills) continue;
                    if (!objects_[f].box.contains(objects_[o].anchor) || !foreign(o, f)) continue;
                    if (point_in_polygon(objects_[o].anchor, *objects_[f].fill)) record(o, f, {0.0, li, objects_[o].anchor});
                }
            }
        }
        report_.spacing_objects_checked = static_cast<int>(std::count(in_scope.begin(), in_scope.end(), 1));
        for (const auto& [pair, hit] : hits) {
            const bool touching = hit.gap <= 0.0;
            add(touching ? FabFindingCode::CopperTouching : FabFindingCode::CopperSpacingViolation,
                names[hit.layer], hit.at, hit.gap, limit, objects_[pair.first].label,
                touching ? "Copper from two separate objects touches"
                         : "The spacing between copper of different nets is below the profile limit")
                .other = objects_[pair.second].label;
        }
        skip_copper("min_copper_spacing");
        if (!one_pad_pairs.empty())
            skip("min_copper_spacing", true, static_cast<int>(one_pad_pairs.size()),
                 "The pads of each of these near pairs have the same number in one footprint, and a pad has no net or the two nets are unconnected nets. They count as one pad");
        int tie_pads = 0;
        for (const auto& o : objects_) tie_pads += o.ties.empty() ? 0 : 1;
        if (tie_pads > 0) skip("min_copper_spacing", true, tie_pads, "The nets that a net tie connects are not compared at its pads");
    }

    void check_edges(double limit) {
        std::vector<Box> skipped;
        const auto edges = board_edges(pcb_, skipped);
        report_.board_edges_checked = static_cast<int>(edges.size());
        if (edges.empty()) {
            return skip("min_copper_to_routed_edge", false, static_cast<int>(skipped.size()), "The board file has no supported Edge.Cuts line");
        }
        std::vector<KiCadArc> arcs(edges.size());
        std::vector<CopperPiece> pieces(edges.size());
        std::vector<Box> boxes;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            const auto& e = edges[i];
            auto& p = pieces[i];
            p.shape = Shape::capsule(e.a, e.b, 0.0);
            p.box = p.shape.bbox();
            if (e.mid) {
                arcs[i].start_um = e.a;
                arcs[i].mid_um = *e.mid;
                arcs[i].end_um = e.b;
                p.arc = &arcs[i];
                for (const auto& c : arcs[i].chords(true))
                    p.box.add(Shape::capsule(c.start_um, c.end_um, 0.5 * c.width_um).bbox());
            }
            boxes.push_back(p.box);
        }
        // Close the small gaps that KiCad accepts, including gaps on a cutout.
        auto contours = find_contours(edges, boxes);
        for (const auto& join : contours.joins) {
            contours.closed_edges.push_back(pieces.size());
            auto& piece = pieces.emplace_back();
            piece.shape = Shape::capsule(join.a, join.b, 0);
            piece.box = piece.shape.bbox();
            boxes.push_back(piece.box);
        }
        SpatialIndex index;
        index.build(boxes, kIndexBucketUm);
        std::map<std::size_t, Hit> hits;
        const auto names = copper_layers();
        for (std::size_t li = 0; li < names.size(); ++li) {
            const auto it = layers_.find(names[li]);
            if (it == layers_.end()) continue;
            for (const auto& p : it->second) {
                // KiCad 10.0.9 exempts only connect pads from the clearance limit.
                const auto* geom = objects_[p.object].pad_geometry;
                if (geom && geom->pad->pad_type == "connect") continue;
                index.query(p.box.inflated(limit), [&](int k) {
                    if (static_cast<std::size_t>(k) >= edges.size()) return;  // joins are for containment only
                    const auto& edge = pieces[static_cast<std::size_t>(k)];
                    const double gap = piece_gap(p, edge);
                    if (!(gap < limit - kLimitEpsUm)) return;
                    const Hit hit{gap, li, gap_position(p, edge)};
                    auto& best = hits[p.object];
                    if (hit.key() < best.key()) best = hit;
                });
            }
        }
        // A pad can be outside the board or in a cutout without touching an edge.
        // Use only closed contours to determine the side. An open outer edge has no inside.
        const bool closed = !contours.closed.empty() && contours.enclose(contours.broken) && contours.enclose(skipped);
        for (std::size_t i = 0; i < objects_.size(); ++i) {
            const auto* geom = objects_[i].pad_geometry;
            if (!geom) continue;
            for (const auto& shape : geom->shapes) {
                const auto box = shape.bbox();
                const Vec2 probe = pad_probe(shape, box);
                bool inside = false;
                if (closed)
                    for (const auto k : contours.closed_edges)
                        if (crosses_ray(probe, pieces[k])) inside = !inside;
                bool cut = false;
                index.query(box, [&](int k) {
                    cut = cuts_pad(pieces[static_cast<std::size_t>(k)], shape);
                    return !cut;
                });
                if (!cut && (!closed || inside)) continue;
                hits.erase(i);
                const auto& layers = geom->pad->copper_layers;
                add(FabFindingCode::CopperToBoardEdge, layers.empty() ? "Edge.Cuts" : layers.front(), probe,
                    0, limit, objects_[i].label, "Part or all of the pad is outside the board outline").other = "Edge.Cuts";
                break;
            }
        }
        for (const auto& [object, hit] : hits) {
            add(FabFindingCode::CopperToBoardEdge, names[hit.layer], hit.at, hit.gap, limit, objects_[object].label,
                "The distance from copper to the board edge is below the profile limit for a routed edge")
                .other = "Edge.Cuts";
        }
        const int broken = static_cast<int>(contours.broken.size());
        if (contours.closed.empty()) {
            skip("min_copper_to_routed_edge", false, broken,
                 "Each Edge.Cuts contour has a free end or a branch. The audit compares the copper only with the lines that exist");
        } else if (broken > 0) {
            const bool inside = contours.enclose(contours.broken);
            skip("min_copper_to_routed_edge", inside, broken,
                 inside
                     ? "These Edge.Cuts contours have a free end or a branch, and each is in the box of a closed contour. "
                       "The audit compares the copper only with their lines"
                     : "These Edge.Cuts contours have a free end or a branch, and one or more are not in the box of a closed "
                       "contour. The board outline can be open. The audit compares the copper only with the lines that exist");
        }
        if (!skipped.empty()) {
            const bool inside = contours.enclose(skipped);
            skip("min_copper_to_routed_edge", inside, static_cast<int>(skipped.size()),
                 inside ? "These Edge.Cuts items have an unsupported shape, and each is in the box of a closed contour. "
                          "The audit does not compare the copper with them"
                        : "These Edge.Cuts items have an unsupported shape, and one or more are not in the box of a closed "
                          "contour. They can be the outline of the board. The audit does not compare the copper with them");
        }
        skip_copper("min_copper_to_routed_edge");
    }

    const KiCadPcb& pcb_;
    const FabCapabilityProfile& profile_;
    FabProfileAuditReport& report_;
    std::map<std::string, int> nets_;
    std::map<const KiCadPad*, ExactPadGeom> pad_geometry_;
    std::vector<CopperObject> objects_;
    std::vector<TieGroup> ties_;
    std::map<std::string, std::vector<CopperPiece>> layers_;
    int graphics_ = 0, unfilled_zones_ = 0, unverified_pads_ = 0, padstacks_ = 0, removable_lands_ = 0;
};

}  // namespace

double arc_shape_gap(const KiCadArc& arc, const Shape& shape) {
    std::vector<double> crossings;
    double d = 0.0;
    if (shape.kind == Shape::Kind::Circle) {
        d = arc.distance_um(shape.a) - shape.r;
    } else if (shape.kind == Shape::Kind::Capsule) {
        d = arc.edge_intersections(shape.a, shape.b, crossings) - shape.r;
    } else if (!point_in_polygon(arc.start_um, shape.pts)) {
        d = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < shape.pts.size(); ++i)
            d = std::min(d, arc.edge_intersections(shape.pts[i], shape.pts[(i + 1) % shape.pts.size()], crossings));
    }
    return std::max(0.0, d - 0.5 * arc.width_um);
}

void check_board_copper_limits(const KiCadPcb& pcb, const FabCapabilityProfile& profile, FabProfileAuditReport& report) {
    CopperLimits(pcb, profile, report).run();
}

}  // namespace kr::detail
