// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/topology_lock.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

#include "board_shapes.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/length_match.hpp"
#include "kr/sexpr.hpp"

namespace kr {
namespace {

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

std::int64_t nm(double um) {
    const double n = um * 1000.0;
    require(std::isfinite(n) && std::abs(n) <= 2147483647 && std::abs(n - std::round(n)) < 1e-5, "resolution");
    return std::llround(n);
}

exact::Point point(Vec2 p) { return {nm(p.x), nm(p.y)}; }

// KiCad stores UUIDs as numbers. Fold only their hexadecimal digits, never
// net names. Refuse IDs that KiCad can replace with a generated identity.
std::string uuid_key(std::string id, const char* reason = "identity") {
    require(id.size() == 36 && id != "00000000-0000-0000-0000-000000000000", reason);
    for (std::size_t i = 0; i < id.size(); ++i) {
        char& c = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            require(c == '-', reason);
        } else {
            if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
            require((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'), reason);
        }
    }
    return id;
}

struct Span {
    std::array<const KiCadSegment*, 2> legs{};
    std::array<Vec2, 2> ends{};
    Vec2 bend;
    bool vertical = false;

    std::int64_t station(Vec2 p) const { return nm(vertical ? p.y : p.x); }
};

Span select_span(const KiCadPcb& pcb, const std::string& first, const std::string& second) {
    const auto first_id = uuid_key(first, "selection"), second_id = uuid_key(second, "selection");
    require(first_id != second_id, "selection");
    Span span;
    for (const auto& s : pcb.segments) {
        const auto id = uuid_key(s.uuid);
        if (id != first_id && id != second_id) continue;
        auto& leg = span.legs[id == first_id ? 0 : 1];
        require(!leg, "selection");
        leg = &s;
    }
    const auto [a, b] = span.legs;
    require(a && b && !a->net_name.empty() && a->net_name == b->net_name && a->layer == b->layer &&
            a->width_um > 0 && a->width_um == b->width_um, "selection");
    const auto* layer = pcb.find_layer(a->layer);
    require(layer && layer->is_copper, "selection");
    const bool start = point(a->start_um) == point(b->start_um) || point(a->start_um) == point(b->end_um);
    span.bend = start ? a->start_um : a->end_um;
    const bool reverse = point(span.bend) == point(b->end_um);
    require(reverse || point(span.bend) == point(b->start_um), "selection");
    span.ends = {start ? a->end_um : a->start_um, reverse ? b->start_um : b->end_um};
    const auto delta = span.ends[1] - span.ends[0];
    span.vertical = std::abs(delta.y) > std::abs(delta.x);
    const auto lo = span.station(span.ends[0]), hi = span.station(span.ends[1]);
    require(std::min(lo, hi) < span.station(span.bend) && span.station(span.bend) < std::max(lo, hi), "corridor");
    return span;
}

void check_intent(const KiCadPcb& pcb, const Span& span, const TopologyMove& move) {
    const auto& net = span.legs[0]->net_name;
    require(!span.legs[0]->locked && !span.legs[1]->locked && !move.protected_nets.contains(net), "protected");
    const auto first = uuid_key(move.first_uuid), second = uuid_key(move.second_uuid);
    const auto selected = [&](const std::vector<std::string>& ids) {
        return std::any_of(ids.begin(), ids.end(), [&](const auto& raw) {
            const auto id = uuid_key(raw);
            return id == first || id == second;
        });
    };
    std::vector<std::string> warnings;
    for (const auto& g : read_protected_nets_from_pcb(pcb, &warnings))
        require(!selected(g.locked_segment_uuids) && std::find(g.nets.begin(), g.nets.end(), net) == g.nets.end(),
                "protected");
    for (const auto& t : read_tuned_spans_from_pcb(pcb, &warnings))
        require(!selected(t.locked_segment_uuids) && t.tuned_net != net, "protected");
    for (const auto& p : read_pair_intents_from_pcb(pcb, &warnings))
        require(p.net_p != net && p.net_n != net, "protected");
    for (const auto& p : discover_diff_pairs_by_name(pcb))
        require(p.net_p != net && p.net_n != net, "protected");
    require(warnings.empty(), "unsupported");
}

// The native reader uses the first occurrence of a field. KiCad can use
// the last one, including a bare locked token after (locked no). Check the
// original records of fixed objects as well as those of the selected legs.
void check_fields(const KiCadSExpr& node, std::set<std::string>& ids) {
    static const std::set<std::string_view> single = {
        "at", "start", "end", "mid", "center", "angle", "pts", "radius", "size", "drill",
        "offset", "width", "stroke", "clearance", "net", "layer", "layers", "locked",
        "remove_unused_layers", "keep_end_layers", "free"
    };
    std::set<std::string_view> seen;
    for (std::size_t i = 1; i < node.size(); ++i) {
        const auto& field = node.items[i];
        if (!field.is_list) {
            if (!field.quoted && field.atom == "locked") require(seen.insert("locked").second, "ambiguous");
            continue;
        }
        const auto& key = field.head();
        if (key == "uuid" || key == "tstamp") {
            require(seen.insert("uuid").second && field.size() == 2 &&
                    ids.insert(uuid_key(field.atom_at(1))).second, "identity");
        } else if (single.contains(key)) {
            require(seen.insert(key).second, "ambiguous");
            if (key == "locked")
                require(field.size() == 1 || (field.size() == 2 && !field.items[1].quoted &&
                        (field.atom_at(1) == "yes" || field.atom_at(1) == "no")), "unsupported");
        }
        if (key == "drill" || key == "stroke") check_fields(field, ids);
    }
    const auto& kind = node.head();
    if (kind == "segment") {
        require(seen.contains("start") && seen.contains("end") && seen.contains("width") &&
                seen.contains("layer") && seen.contains("net"), "ambiguous");
    } else if (kind == "via" || kind == "pad") {
        require(seen.contains("at") && seen.contains("size") && seen.contains("layers"), "ambiguous");
    } else if (kind == "footprint" || kind == "module") {
        require(seen.contains("at") && seen.contains("layer"), "ambiguous");
    }
}

// A group can lock a member without its own lock, and a generator can
// own a length-tuned track.
void check_records(const KiCadSExpr& parent, std::set<std::string>& ids) {
    for (const auto& node : parent.items) {
        if (!node.is_list) continue;
        const auto& kind = node.head();
        check_fields(node, ids);
        if (kind == "footprint" || kind == "module") {
            check_records(node, ids);
        } else if (kind == "segment" || kind == "via" || kind == "pad") {
            require(!node.find("padstack") && !node.find("teardrops") && !node.find("backdrill"), "unsupported");
        } else {
            require(kind != "group" && kind != "generated" && kind != "zone" &&
                    kind != "arc" && !detail::on_copper_layer(node), "unsupported");
        }
    }
}

struct Observation {
    SpanTopology topology;
    double gap = std::numeric_limits<double>::infinity();
    bool sweep_clear = true;
};

// A cut normal to the dominant axis meets this monotone path exactly once.
// Order the cuts from the first anchor. For equal stations use the stable ID.
// The cuts record passage order. The sweep below also checks the complete
// shapes between cuts, including obstacles with centres outside the span.
Observation observe(const KiCadPcb& pcb, const Span& span, const Vec2* old = nullptr) {
    require(pcb.warnings.empty(), "unsupported");
    std::set<std::string> ids;
    check_records(pcb.root, ids);
    // The imported model is public. Each copper object must still refer to
    // a distinct identity from the file when the caller compares a span.
    const auto identify = [&](const std::string& raw) {
        auto id = uuid_key(raw);
        require(ids.erase(id) == 1, "identity");
        return id;
    };
    Observation result;
    auto& t = result.topology;
    t.net = span.legs[0]->net_name;
    t.layers = {span.legs[0]->layer, span.legs[1]->layer};
    t.anchors_nm = {point(span.ends[0]), point(span.ends[1])};
    const auto& layer = t.layers[0];
    const double radius = span.legs[0]->width_um / 2;
    const auto start = span.station(span.ends[0]), finish = span.station(span.ends[1]);
    const int direction = start < finish ? 1 : -1;
    std::vector<std::tuple<std::int64_t, std::string, int>> cuts;
    const auto cut = [&](Vec2 p, const std::string& id) {
        const auto u = span.station(p);
        if (u <= std::min(start, finish) || u >= std::max(start, finish)) return;
        const bool first = (u - span.station(span.bend)) * direction <= 0;
        const auto bend = point(span.bend);
        const int side = first ? exact::orientation(t.anchors_nm[0], bend, point(p))
                               : exact::orientation(bend, t.anchors_nm[1], point(p));
        require(side != 0, "contact");
        cuts.emplace_back((u - start) * direction, id, side);
    };

    std::array<Shape, 2> sweeps;
    if (old) {
        // Linear motion of the bend sweeps one triangle per leg.
        for (int i = 0; i < 2; ++i) sweeps[i] = Shape::polygon({span.ends[i], *old, span.bend});
    }
    // Only centre contacts at fixed ends are admissible. The other leg must
    // stay clear even of those objects. Refuse any interior same-net contact.
    const auto check = [&](const Shape& shape, bool same, int anchor = -1, double local_floor = 0) {
        for (int i = 0; i < 2; ++i) {
            if (i == anchor) continue;
            const auto end = span.ends[i];
            const double gap = dist_segment_shape(end, span.bend, shape) - radius;
            require(gap > kZeroGap, "contact");
            if (!same) {
                result.gap = std::min(result.gap, gap);
                if (old && local_floor > 0) require(gap >= local_floor + 10, "clearance");
            }
            if (old && !(dist_shape_shape(sweeps[i], shape) > radius + kZeroGap)) result.sweep_clear = false;
        }
    };
    const auto anchor_at = [&](Vec2 p, const std::string& id) {
        for (int i = 0; i < 2; ++i) {
            if (point(p) == t.anchors_nm[i]) {
                t.contacts[i].insert(id);
                return i;
            }
        }
        return -1;
    };
    for (const auto& fp : pcb.footprints) {
        if (!fp.uuid.empty()) identify(fp.uuid);
        for (const auto& pad : fp.pads) {
            const auto id = identify(pad.uuid);
            require(pad.has_layer_list && pad.size_um.x > 0 && pad.size_um.y > 0 &&
                    (pad.pad_shape == "circle" || pad.pad_shape == "rect" || pad.pad_shape == "oval") &&
                    point(pad.drill_offset_um) == exact::Point{}, "unsupported");
            const bool copper = pad.on_layer(layer);
            const auto hole = pad.hole_shape_world();
            if (!copper && !hole) continue;
            const bool same = copper && pad.net_name == t.net;
            const int anchor = same ? anchor_at(pad.position_um, "pad:" + id) : -1;
            if (copper) check(pad.copper_shape_world(), same, anchor, pad.effective_clearance_um(fp).value_or(0));
            if (hole) check(*hole, same, anchor);
            if (anchor < 0) cut(pad.position_um, "pad:" + id);
        }
    }
    const auto layers = pcb.copper_layer_names();
    for (const auto& via : pcb.vias) {
        const auto id = identify(via.uuid);
        require(via.size_um >= via.drill_um && via.drill_um > 0 &&
                !via.remove_unused_layers && via.span_layers.size() >= 2 &&
                std::find(layers.begin(), layers.end(), via.start_layer) != layers.end() &&
                std::find(layers.begin(), layers.end(), via.end_layer) != layers.end() &&
                (via.via_type != "through" || via.span_layers == layers), "unsupported");
        t.via_spans.emplace(id, via.span_layers);
        if (!via.spans_layer(layer)) continue;
        const bool same = via.net_name == t.net;
        const int anchor = same ? anchor_at(via.position_um, "via:" + id) : -1;
        check(Shape::circle(via.position_um, via.size_um / 2), same, anchor);
        if (anchor < 0) cut(via.position_um, "via:" + id);
    }
    for (const auto& s : pcb.segments) {
        const auto key = identify(s.uuid);
        if (&s == span.legs[0] || &s == span.legs[1] || s.layer != layer) continue;
        require(s.width_um > 0 && point(s.start_um) != point(s.end_um), "unsupported");
        const bool same = s.net_name == t.net;
        int anchor = -1;
        if (same) {
            const auto id = "branch:" + key;
            anchor = anchor_at(s.start_um, id);
            const auto end = anchor_at(s.end_um, id);
            require(anchor < 0 || end < 0, "contact");
            if (end >= 0) anchor = end;
            if (anchor >= 0) {
                const auto a = span.ends[anchor];
                const auto ray = (end >= 0 ? s.start_um : s.end_um) - a;
                // An outward ray cannot exchange order with the moving leg.
                require(dot(ray, span.bend - a) <= 0, "contact");
            }
        }
        check(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), same, anchor);
        cut(s.start_um, key + ":start");
        cut(s.end_um, key + ":end");
    }
    require(!t.contacts[0].empty() && !t.contacts[1].empty(), "contact");
    bool inside = false;
    for (const auto& loop : detail::density_contours(pcb)) {
        if (point_in_polygon(span.bend, loop)) inside = !inside;
        for (std::size_t i = 0; i < loop.size(); ++i)
            check(Shape::capsule(loop[i], loop[(i + 1) % loop.size()], kArcChordErrorUm), false);
    }
    require(inside, "outline");
    std::sort(cuts.begin(), cuts.end());
    for (const auto& [station, id, side] : cuts) t.passages.emplace_back(id, side);
    return result;
}

std::string mm(double um) {
    auto n = nm(um);
    std::string value = n < 0 ? "-" : "";
    n = std::abs(n);
    value += std::to_string(n / 1000000);
    if (n % 1000000) {
        value.push_back('.');
        value += std::to_string(1000000 + n % 1000000).substr(1);
        while (value.back() == '0') value.pop_back();
    }
    return value;
}

// Change only the two coordinate pairs. In particular, keep the segment
// UUIDs, directions, lock fields, comments and all unselected bytes.
std::string shifted(const KiCadPcb& pcb, const Span& span, Vec2 target) {
    const auto coords = mm(target.x) + " " + mm(target.y);
    std::map<std::size_t, std::size_t, std::greater<>> edits;
    for (const auto* leg : span.legs) {
        const auto& node = pcb.root.items.at(leg->top_level_index);
        require(node.find("uuid") != nullptr, "selection");
        const auto* p = node.find(point(leg->start_um) == point(span.bend) ? "start" : "end");
        require(p && p->size() == 3, "selection");
        edits.emplace(p->items[1].byte_start, p->items[2].byte_end);
    }
    auto bytes = pcb.raw_text;
    for (auto [start, end] : edits) bytes.replace(start, end - start, coords);
    return bytes;
}

}  // namespace

SpanTopology span_topology(const KiCadPcb& pcb, const std::string& first, const std::string& second) {
    return observe(pcb, select_span(pcb, first, second)).topology;
}

TopologyResult move_with_topology_lock(std::string_view input, const TopologyMove& request) {
    TopologyResult result;
    result.board = input;
    try {
        const auto pcb = read_kicad_pcb(input);
        const auto span = select_span(pcb, request.first_uuid, request.second_uuid);
        check_intent(pcb, span, request);
        require(std::isfinite(request.clearance_um) && request.clearance_um > 0, "clearance");
        require(span.station(span.bend) == span.station(request.target_um) &&
                point(span.bend) != point(request.target_um), "corridor");

        const auto before = observe(pcb, span);
        result.before = before.topology;
        result.before_um = before.gap;
        const auto candidate = read_kicad_pcb(shifted(pcb, span, request.target_um));
        const auto moved = select_span(candidate, request.first_uuid, request.second_uuid);
        require(point(moved.bend) == point(request.target_um), "resolution");
        const auto after = observe(candidate, moved, &span.bend);
        result.after = after.topology;
        result.after_um = after.gap;
        require(result.before == result.after, "topology");
        require(after.gap >= request.clearance_um + 10 && after.gap > before.gap + kZeroGap, "clearance");
        require(after.sweep_clear, "sweep");
        result.board = candidate.raw_text;
    } catch (const ParseError&) {
        result.refusal = "invalid board";
    } catch (const std::invalid_argument& error) {
        result.refusal = error.what();
    }
    return result;
}

}  // namespace kr
