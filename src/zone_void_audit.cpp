// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_void_audit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "board_shapes.hpp"
#include "kr/dru_rules.hpp"
#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;

const Json& field(const Json& value, const char* name, Kind kind) {
    auto i = value.obj_val.find(name);
    if (i == value.obj_val.end() || i->second.kind != kind ||
        (kind == Kind::String && i->second.str_val.empty()) ||
        (kind == Kind::Array && i->second.arr_val.empty()))
        throw std::invalid_argument(std::string("Invalid void field: ") + name);
    return i->second;
}

void fields(const Json& value, std::size_t count) {
    if (value.obj_val.size() != count) throw std::invalid_argument("Check the void specification fields.");
}

ZoneVoidLimit limit(const Json& value) {
    ZoneVoidLimit result;
    result.name = field(value, "name", Kind::String).str_val;
    result.min_um = field(value, "min_um", Kind::Number).num_val;
    if (value.obj_val.contains("max_um")) result.max_um = field(value, "max_um", Kind::Number).num_val;
    fields(value, result.max_um ? 3 : 2);
    const double upper = result.max_um.value_or(result.min_um);
    if (result.min_um < 0 || upper < result.min_um || upper > 1e9)
        throw std::invalid_argument("Invalid void limits.");
    return result;
}

std::vector<ZoneVoidCheck> read_checks(std::string_view text) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    fields(root, 2);
    if (field(root, "schema_version", Kind::Number).num_val != 1)
        throw std::invalid_argument("Use void schema version 1.");
    std::vector<ZoneVoidCheck> checks;
    std::set<std::pair<std::string, std::string>> regions;
    for (const auto& region : field(root, "regions", Kind::Array).arr_val) {
        fields(region, 4);
        const auto& layer = field(region, "layer", Kind::String).str_val;
        const auto& zone = field(region, "zone_uuid", Kind::String).str_val;
        if (!regions.emplace(layer, zone).second) throw std::invalid_argument("Duplicate void region.");
        const auto base = limit(field(region, "default", Kind::Object));
        std::set<std::string> objects;
        for (const auto& object : field(region, "objects", Kind::Array).arr_val) {
            auto& row = checks.emplace_back();
            row.layer = layer;
            row.zone_uuid = zone;
            row.default_limit = base;
            row.object_uuid = field(object, "uuid", Kind::String).str_val;
            if (!objects.insert(row.object_uuid).second) throw std::invalid_argument("Duplicate void object.");
            if (object.obj_val.contains("exception")) row.exception = limit(field(object, "exception", Kind::Object));
            fields(object, row.exception ? 2 : 1);
        }
    }
    std::sort(checks.begin(), checks.end(), [](const auto& a, const auto& b) {
        return std::tie(a.layer, a.zone_uuid, a.object_uuid) < std::tie(b.layer, b.zone_uuid, b.object_uuid);
    });
    return checks;
}

// Split the zone into copper and empty trapezoids. Each ring has its own
// parity bit. This cancels the two sides of a bridge to a hole in a fill.
enum class RingKind { Outline, Cutout, Fill };
struct Edge {
    Vec2 a, b;
    std::size_t ring;
    double x(double y) const { return a.x + (b.x - a.x) * ((y - a.y) / (b.y - a.y)); }
};

struct Cell {
    double low, high;
    double left_low, right_low, left_high, right_high;
    double area;
    bool copper;
    std::size_t component;
};

struct Section {
    std::vector<Cell> cells;
    std::vector<std::size_t> previous;

    std::size_t root(std::size_t i) {
        while (cells[i].component != i) {
            cells[i].component = cells[cells[i].component].component;
            i = cells[i].component;
        }
        return i;
    }

    // Join empty spans across a row only if they share a length, not a point.
    void strip(std::vector<const Edge*>& active, const std::vector<RingKind>& kinds,
               std::vector<bool>& inside, double low, double high) {
        const double mid = std::midpoint(low, high);
        std::sort(active.begin(), active.end(), [mid](auto a, auto b) { return a->x(mid) < b->x(mid); });
        std::vector<std::size_t> current;
        auto prior = previous.begin();
        int holes = 0, fills = 0;
        const Edge* left = nullptr;
        for (const auto* right : active) {
            if (left && inside[0] && holes == 0 && right->x(mid) > left->x(mid)) {
                const double a = left->x(low), b = right->x(low);
                const double c = right->x(high), d = left->x(high);
                const auto id = cells.size();
                const double area = (right->x(mid) - left->x(mid)) * (high - low);
                cells.push_back({low, high, a, b, d, c, area, fills > 0, id});
                if (!fills) {
                    if (!current.empty() && cells[current.back()].right_low == a &&
                        cells[current.back()].right_high == d)
                        cells[id].component = root(current.back());
                    while (prior != previous.end() && cells[*prior].right_high <= a) ++prior;
                    for (auto i = prior; i != previous.end() && cells[*i].left_high < b; ++i) {
                        const auto& top = cells[*i];
                        if (std::min(top.right_high, b) - std::max(top.left_high, a) > kZeroGap)
                            cells[root(*i)].component = root(id);
                    }
                    current.push_back(id);
                }
            }
            const auto r = right->ring;
            inside[r] = !inside[r];
            if (kinds[r] == RingKind::Cutout) holes += inside[r] ? 1 : -1;
            if (kinds[r] == RingKind::Fill) fills += inside[r] ? 1 : -1;
            left = right;
        }
        previous = std::move(current);
    }
};

std::vector<Cell> section(const KiCadZone& zone, const std::string& layer) {
    std::vector<Edge> edges;
    std::vector<RingKind> kinds;
    std::vector<double> rows;
    auto add = [&](const auto& points, RingKind kind) {
        if (points.size() < 3) return;
        Vec2 a = points.back();
        for (auto b : points) {
            rows.push_back(b.y);
            if (a.y < b.y) edges.push_back({a, b, kinds.size()});
            if (b.y < a.y) edges.push_back({b, a, kinds.size()});
            a = b;
        }
        kinds.push_back(kind);
    };
    if (zone.outline_um.size() < 3) return {};
    add(zone.outline_um, RingKind::Outline);
    for (const auto& hole : zone.cutouts_um) add(hole, RingKind::Cutout);
    for (const auto& fill : zone.filled_polygons)
        if (fill.layer == layer) add(fill.pts_um, RingKind::Fill);
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    std::sort(edges.begin(), edges.end(), [](auto& a, auto& b) { return a.a.y < b.a.y; });
    std::vector<bool> inside(kinds.size());
    std::vector<const Edge*> active;
    Section result;
    auto next = edges.begin();
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const double lo = rows[i - 1], hi = rows[i];
        std::erase_if(active, [lo](auto e) { return e->b.y <= lo; });
        while (next != edges.end() && next->a.y <= lo) active.push_back(&*next++);
        // A change in edge order is a crossing. Insert each edge in the
        // upper order to visit just the pairs that cross within this strip.
        std::vector<double> cuts{lo, hi};
        std::sort(active.begin(), active.end(), [lo](auto a, auto b) { return a->x(lo) < b->x(lo); });
        for (std::size_t j = 1; j < active.size(); ++j) {
            for (std::size_t k = j; k > 0; --k) {
                const double b = active[k]->x(hi) - active[k - 1]->x(hi);
                if (b >= 0) break;
                const double a = active[k]->x(lo) - active[k - 1]->x(lo);
                if (a > 0) cuts.push_back(lo + (hi - lo) * (a / (a - b)));
                std::swap(active[k], active[k - 1]);
            }
        }
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t j = 1; j < cuts.size(); ++j)
            if (cuts[j] > cuts[j - 1]) result.strip(active, kinds, inside, cuts[j - 1], cuts[j]);
    }
    for (auto& cell : result.cells) cell.component = result.root(cell.component);
    return std::move(result.cells);
}

struct ArcBand {
    Vec2 center, start_ray, end_ray;
    double radius;
};

struct Signal {
    std::string net;
    std::vector<Shape> copper;
    ClearanceQuery query;
    std::optional<ArcBand> arc;
};

// Clip a convex cell at a line through the centre of the arc.
std::vector<Vec2> half(const std::vector<Vec2>& points, Vec2 center, Vec2 ray) {
    std::vector<Vec2> result;
    Vec2 a = points.back();
    double sa = cross(ray, a - center);
    for (auto b : points) {
        const double sb = cross(ray, b - center);
        if (sa * sb < 0) result.push_back(a + (b - a) * (sa / (sa - sb)));
        if (sb >= 0) result.push_back(b);
        a = b;
        sa = sb;
    }
    return result;
}

// Offset the signal copper by a disk. The offset of a polygon is the
// polygon and one capsule along each edge. Keep the round ends circular.
struct Envelope {
    std::vector<Shape> parts;
    Box bounds;
    double area;
    std::optional<ArcBand> arc;

    Envelope(const Signal& signal, double gap) : arc(signal.arc) {
        for (auto part : signal.copper) {
            if (part.kind != Shape::Kind::Polygon) {
                part.r += gap;
            } else if (gap > 0) {
                auto a = part.pts.back();
                for (auto b : part.pts) {
                    if (norm(b - a) > 0) parts.push_back(Shape::capsule(a, b, gap));
                    a = b;
                }
            }
            parts.push_back(std::move(part));
        }
        for (const auto& part : parts) bounds.add(part.bbox());
        area = solid_union_area(parts);
        if (arc) bounds = Shape::circle(arc->center, arc->radius + parts[0].r).bbox();
    }

    // Within the angular sweep the closest point is on a radius. Outside
    // the sweep it is an endpoint. Split the cell at both radii and use
    // circular boundaries for the annulus and for the two end caps.
    double arc_overlap(const Shape& cell) const {
        const auto& [center, start, end, radius] = *arc;
        const double width = parts[0].r;
        const bool major = cross(start, end) < 0;
        double sum = 0;
        for (bool after : {false, true}) {
            const auto side = half(cell.pts, center, after ? start : start * -1);
            if (side.size() < 3) continue;
            for (bool before : {false, true}) {
                const auto piece = Shape::polygon(half(side, center, before ? end * -1 : end));
                if (piece.pts.size() < 3) continue;
                const double size = solid_union_area({piece});
                if (size == 0) continue;
                auto disk = [&](double r) {
                    if (r <= 0) return 0.0;
                    const auto circle = Shape::circle(center, r);
                    return solid_union_area({circle}) + size - solid_union_area({circle, piece});
                };
                const bool radial = major ? (after || before) : (after && before);
                const double part = radial ? disk(radius + width) - disk(radius - width)
                    : area + size - solid_union_area({parts[0], parts[1], piece});
                sum += std::clamp(part, 0.0, size);
            }
        }
        return sum;
    }

    double overlap(const Cell& cell) {
        if (bounds.y1 <= cell.low || cell.high <= bounds.y0 ||
            bounds.x1 <= std::min(cell.left_low, cell.left_high) ||
            bounds.x0 >= std::max(cell.right_low, cell.right_high)) return 0;
        auto polygon = Shape::polygon({{cell.left_low, cell.low}, {cell.right_low, cell.low},
                                       {cell.right_high, cell.high}, {cell.left_high, cell.high}});
        if (arc) return std::clamp(arc_overlap(polygon), 0.0, cell.area);
        parts.push_back(std::move(polygon));
        const double both = solid_union_area(parts);
        parts.pop_back();
        return std::clamp(area + cell.area - both, 0.0, cell.area);
    }
};

std::uint64_t layer_mask(const DruRuleEngine& engine, const std::vector<std::string>& layers) {
    std::uint64_t mask = 0;
    for (const auto& layer : layers) {
        const int index = engine.layer_index(layer);
        if (index >= 0 && index < 64) mask |= std::uint64_t{1} << index;
    }
    return mask;
}

std::optional<Signal> signal_object(const KiCadPcb& pcb, const ZoneVoidCheck& row,
                                   const DruRuleEngine& engine,
                                   const std::map<const KiCadPad*, detail::ExactPadGeom>& pads) {
    Signal signal;
    auto& query = signal.query;
    int count = 0;
    for (const auto& track : pcb.segments) {
        if (track.uuid != row.object_uuid) continue;
        ++count;
        if (!(track.width_um > 0)) return {};
        signal.net = track.net_name;
        query.layer_mask_a = layer_mask(engine, {track.layer});
        signal.copper.push_back(Shape::capsule(track.start_um, track.end_um, track.width_um / 2));
        query.segment_um = {track.start_um, track.end_um};
        query.type_a = DruItemType::Track;
    }
    for (const auto& arc : pcb.arcs) {
        if (arc.uuid != row.object_uuid) continue;
        ++count;
        if (!(arc.width_um > 0)) return {};
        signal.net = arc.net_name;
        query.layer_mask_a = layer_mask(engine, {arc.layer});
        query.type_a = DruItemType::Track;
        query.point_um = arc.point_at(0.5);
        const auto a = arc.mid_um - arc.start_um, b = arc.end_um - arc.start_um;
        const double d = 2 * cross(a, b);
        if (d == 0) {
            signal.copper.push_back(Shape::capsule(arc.start_um, arc.end_um, arc.width_um / 2));
            query.segment_um = {arc.start_um, arc.end_um};
            continue;
        }
        const Vec2 offset{(dot(a, a) * b.y - dot(b, b) * a.y) / d,
                          (dot(b, b) * a.x - dot(a, a) * b.x) / d};
        signal.arc = ArcBand{arc.start_um + offset, offset * -1, b - offset, norm(offset)};
        if (d < 0) std::swap(signal.arc->start_ray, signal.arc->end_ray);
        signal.copper = {Shape::circle(arc.start_um, arc.width_um / 2),
                         Shape::circle(arc.end_um, arc.width_um / 2)};
    }
    for (const auto& via : pcb.vias) {
        if (via.uuid != row.object_uuid) continue;
        ++count;
        if (!via.spans_layer(row.layer) || via.remove_unused_layers || !via.padstack_raw.empty() ||
            !(via.size_um > 0)) return {};
        signal.net = via.net_name;
        query.layer_mask_a = layer_mask(engine, via.span_layers);
        signal.copper.push_back(Shape::circle(via.position_um, via.size_um / 2));
        query.point_um = via.position_um;
        query.type_a = DruItemType::Via;
    }
    for (const auto& [pad, geometry] : pads) {
        if (pad->uuid != row.object_uuid) continue;
        ++count;
        if (geometry.unverified || !pad->on_layer(row.layer) || pad->pad_type == "np_thru_hole") return {};
        signal.net = pad->net_name;
        query.layer_mask_a = layer_mask(engine, pad->copper_layers);
        signal.copper = geometry.shapes;
        query.point_um = pad->position_um;
        query.type_a = DruItemType::Pad;
        query.pad_uuid_a = pad->uuid;
        query.footprint_ref_a = pad->footprint_ref;
    }
    if (count != 1 || !query.layer_mask_a || signal.net.empty() || signal.copper.empty()) return {};
    return signal;
}

void measure(ZoneVoidCheck& row, const Signal& signal, const std::vector<Cell>& cells) {
    Envelope object(signal, 0);
    Envelope required(signal, *row.effective_min_um);
    // Limit the maximum check to empty components under this object. Do
    // not charge a separate hole on the same layer to this signal.
    std::set<std::size_t> voids;
    double covered = 0, missing = 0;
    for (const auto& cell : cells) {
        const double under = object.overlap(cell);
        covered += under;
        if (cell.copper) missing += required.overlap(cell);
        else if (under > kZeroGap) voids.insert(cell.component);
    }
    if (covered <= kZeroGap) {
        row.reason = "The signal is outside the copper region.";
        return;
    }
    row.location_um = signal.query.point_um.value_or(Vec2{std::midpoint(object.bounds.x0, object.bounds.x1),
                                                         std::midpoint(object.bounds.y0, object.bounds.y1)});
    // Round areas to the nearest square nanometre.
    auto area = [](double value) { return std::round(value * 1e6) / 1e6; };
    row.missing_um2 = area(missing);
    if (row.rule().max_um) {
        Envelope permitted(signal, *row.rule().max_um);
        double excess = 0;
        for (const auto& cell : cells)
            if (!cell.copper && voids.contains(cell.component)) excess += cell.area - permitted.overlap(cell);
        row.excess_um2 = area(excess);
        if (*row.rule().max_um < *row.native_min_um)
            row.reason = "The maximum void is smaller than the native clearance.";
    }
    row.status = *row.missing_um2 > 0 || row.excess_um2.value_or(0) > 0 || !row.reason.empty() ? "fail" : "pass";
}

}  // namespace

std::vector<ZoneVoidCheck> audit_zone_voids(const ZoneRefillPreview& preview, std::string_view specification) {
    auto checks = read_checks(specification);
    const auto* pcb = preview.electrical_board();
    if (!pcb) {
        for (auto& row : checks) row.reason = "Verify the zone fill after the last edit.";
        return checks;
    }
    DruRuleEngine engine;
    try {
        KiCadDesignRules rules;
        if (!preview.project_bytes().empty()) rules = parse_kicad_project_rules(preview.project_bytes());
        DruEngineConfig config;
        config.raw_dru_text = preview.rule_bytes();
        engine = DruRuleEngine::compile(*pcb, rules, config);
    } catch (const std::runtime_error& error) {
        for (auto& row : checks) row.reason = error.what();
        return checks;
    }
    const auto pads = detail::exact_pad_geometry(*pcb);
    const KiCadZone* prior = nullptr;
    std::string layer;
    std::vector<Cell> cells;
    for (auto& row : checks) {
        const auto zone = std::find_if(pcb->zones.begin(), pcb->zones.end(),
                                       [&](const auto& z) { return z.uuid == row.zone_uuid; });
        const int index = engine.layer_index(row.layer);
        if (index < 0 || zone == pcb->zones.end() || zone->is_keepout || !zone->on_layer(row.layer)) {
            row.reason = "Cannot find the copper region on this layer.";
            continue;
        }
        auto signal = signal_object(*pcb, row, engine, pads);
        if (!signal || signal->net == zone->net_name) {
            row.reason = "Cannot identify one signal object on a different net.";
            continue;
        }
        auto& query = signal->query;
        query.net_a = engine.net_index(signal->net);
        query.net_b = engine.net_index(zone->net_name);
        query.type_b = DruItemType::Zone;
        query.layer_mask_b = layer_mask(engine, zone->layers);
        query.layer_idx = index;
        if (!engine.ok() || query.net_a < 0 || query.net_b < 0 ||
            (signal->arc && engine.clearance_table_info().area_rules)) {
            row.reason = "Cannot resolve the native clearance.";
            continue;
        }
        const auto native = engine.query_clearance(query);
        if (native.conflict) {
            row.reason = native.conflict_reason;
            continue;
        }
        row.native_min_um = std::max(zone->clearance_um, native.effective_um);
        row.native_rule = zone->clearance_um >= native.effective_um ? "zone.clearance" : native.source_name;
        row.effective_min_um = std::max(*row.native_min_um, row.rule().min_um);
        if (prior != &*zone || layer != row.layer) {
            prior = &*zone;
            layer = row.layer;
            cells = section(*zone, layer);
        }
        if (std::none_of(cells.begin(), cells.end(), [](const Cell& cell) { return cell.copper; })) {
            row.reason = "The region has no verified copper on this layer.";
            continue;
        }
        measure(row, *signal, cells);
    }
    return checks;
}

}  // namespace kr
