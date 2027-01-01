// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/local_clearance.hpp"

#include "board_shapes.hpp"
#include "kr/dru_rules.hpp"
#include "kr/gui_document.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Cause = ClearanceFallback;

// Compare the actual source records, including fields the geometry reader does
// not expose. A byte offset in one revision cannot identify an object in another.
struct Dependencies {
    std::optional<std::string> project, rules;
    std::vector<std::string> layers, zones, footprints, other;
    std::vector<std::pair<std::string, std::string>> inferred_pairs, fixed_keys;
    struct Record {
        std::string bytes, net;
        bool operator==(const Record&) const = default;
    };
    std::map<std::string, Record> copper;
    bool indexed = true;

    Cause compare(const Dependencies& old) const {
        if (!indexed || !old.indexed) return Cause::incomplete_index;
        if (project != old.project || rules != old.rules) return Cause::rules_changed;
        if (layers != old.layers) return Cause::layers_changed;
        if (zones != old.zones) return Cause::zone_refill;
        if (footprints != old.footprints) return Cause::footprint_changed;
        if (fixed_keys != old.fixed_keys) return Cause::incomplete_index;
        if (other != old.other || inferred_pairs != old.inferred_pairs) return Cause::unknown_dependency;
        return Cause::none;
    }
};

struct Item {
    ClearanceSide side;
    DruItemType type;
    std::string layer;
    std::uint64_t mask;
    std::vector<Shape> shapes;
    const KiCadArc* arc = nullptr;
    std::string pad, footprint;
    Box box;
    double zone_limit = 0;

    std::optional<std::pair<Vec2, Vec2>> segment() const {
        if (type != DruItemType::Track) return {};
        if (arc) return std::pair{arc->start_um, arc->end_um};
        return std::pair{shapes.front().a, shapes.front().b};
    }
};

double gap(const Item& a, const Item& b) {
    if (a.arc && b.arc)
        return std::max(0.0, a.arc->arc_distance_um(*b.arc) - (a.arc->width_um + b.arc->width_um) / 2);
    if (b.arc) return gap(b, a);
    double best = std::numeric_limits<double>::infinity();
    for (const auto& y : b.shapes) {
        if (a.arc)
            best = std::min(best, std::max(0.0, a.arc->distance_to_shape_um(y) - a.arc->width_um / 2));
        else
            for (const auto& x : a.shapes) best = std::min(best, dist_shape_shape(x, y));
    }
    return best;
}

const GuiDesign& design_of(const GuiSnapshot& snapshot) {
    if (!snapshot.design) throw std::invalid_argument("The clearance check needs a document.");
    return *snapshot.design;
}

class Check {
    const GuiDesign& design;
    KiCadPcb pcb;
    DruRuleEngine engine;
    std::vector<Item> items;
    double reach = kZeroGap;
    NetClearance* selected = nullptr;

    std::string key(std::size_t offset, const std::string& uuid) {
        const auto it = design.object_keys.find(offset);
        if (it != design.object_keys.end() && !it->second.empty()) {
            if (uuid.empty() || it->second == "uuid:" + uuid) return it->second;
            input.indexed = false;
            if (it->second.starts_with("duplicate:")) return it->second;
        }
        input.indexed = false;
        return uuid.empty() ? "offset:" + std::to_string(offset) : "uuid:" + uuid;
    }

    std::string copper_key(const auto& object) {
        const auto id = key(object.byte_start, object.uuid);
        auto raw = design.board.substr(object.byte_start, object.byte_end - object.byte_start);
        if (!input.copper.emplace(id, Dependencies::Record{std::move(raw), object.net_name}).second)
            input.indexed = false;
        return id;
    }

    void dependencies() {
        input.project = design.project;
        input.rules = design.rules;
        // A distant insertion can supply the missing leg of a differential pair.
        // A custom rule can then change the limit for two untouched objects.
        if (design.rules)
            for (const auto& pair : discover_diff_pairs_by_name(pcb))
                input.inferred_pairs.emplace_back(pair.net_p, pair.net_n);
        for (const auto& node : pcb.root.items) {
            if (!node.is_list) continue;
            const auto& tag = node.head();
            if (tag == "segment" || tag == "via" || tag == "arc") continue;
            auto raw = design.board.substr(node.byte_start, node.byte_end - node.byte_start);
            if (tag == "layers") input.layers.push_back(std::move(raw));
            else if (tag == "zone") input.zones.push_back(std::move(raw));
            else if (tag == "footprint" || tag == "module") input.footprints.push_back(std::move(raw));
            else input.other.push_back(std::move(raw));
        }
    }

    void add(ClearanceSide side, DruItemType type, const std::vector<std::string>& layers,
             const std::vector<Shape>& shapes, const KiCadArc* arc = nullptr,
             const KiCadPad* pad = nullptr, double zone_limit = 0) {
        Box box;
        for (const auto& shape : shapes) box.add(shape.bbox());
        // Only the broad phase uses enclosing chords. Measure the circular arc itself.
        if (arc)
            for (const auto& chord : arc->chords(true))
                box.add(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2).bbox());
        if (box.empty() || layers.empty()) {
            report.problems.push_back("Missing copper geometry or layer for " + side.object);
            return;
        }
        std::uint64_t mask = 0;
        for (const auto& layer : layers) {
            const int i = engine.layer_index(layer);
            if (i < 0 || i >= 64) report.problems.push_back("Unknown copper layer for " + side.object);
            else mask |= std::uint64_t{1} << i;
        }
        for (const auto& layer : layers)
            items.push_back({side, type, layer, mask, shapes, arc, pad ? pad->uuid : "",
                             pad ? pad->footprint_ref : "", box, zone_limit});
    }

    void collect() {
        for (const auto& s : pcb.segments)
            add({copper_key(s), s.net_name, s.start_um.x, s.start_um.y}, DruItemType::Track,
                {s.layer}, {Shape::capsule(s.start_um, s.end_um, s.width_um / 2)});
        for (const auto& a : pcb.arcs)
            add({copper_key(a), a.net_name, a.start_um.x, a.start_um.y}, DruItemType::Track,
                {a.layer}, {}, &a);
        for (const auto& v : pcb.vias)
            add({copper_key(v), v.net_name, v.position_um.x, v.position_um.y}, DruItemType::Via,
                v.span_layers, {Shape::circle(v.position_um, v.size_um / 2)});
        const auto geometry = detail::exact_pad_geometry(pcb);
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
                const auto& g = geometry.at(&pad);
                const auto id = key(pad.byte_start, pad.uuid);
                input.fixed_keys.emplace_back(id, pad.net_name);
                if (g.unverified) report.problems.push_back("Unverified pad copper for " + id);
                reach = std::max(reach, pad.effective_clearance_um(fp).value_or(0));
                add({id, pad.net_name, pad.position_um.x, pad.position_um.y},
                    pad.pad_type == "thru_hole" ? DruItemType::PTH : DruItemType::Pad,
                    pad.copper_layers, g.shapes, nullptr, &pad);
            }
        }
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout) continue;
            reach = std::max(reach, zone.clearance_um);
            const auto id = key(zone.byte_start, zone.uuid);
            input.fixed_keys.emplace_back(id, zone.net_name);
            if (pcb.root.items.at(zone.top_level_index).find_all("filled_polygon").size() != zone.filled_polygons.size())
                report.problems.push_back("Incomplete zone fill for " + id);
            for (const auto& fill : zone.filled_polygons) {
                const auto p = fill.pts_um.front();
                add({id, zone.net_name, p.x, p.y}, DruItemType::Zone,
                    {fill.layer}, {Shape::polygon(fill.pts_um)}, nullptr, nullptr, zone.clearance_um);
            }
        }
        std::set<std::string> fixed;
        for (const auto& [id, net] : input.fixed_keys)
            if (input.copper.contains(id) || !fixed.insert(id).second) input.indexed = false;
        // Both traversals must evaluate the same orientation, even for equal rule floors.
        std::ranges::stable_sort(items, {}, &Item::side);
    }

    void measure(const Item& a, const Item& b) {
        if (a.type == DruItemType::Zone && b.type == DruItemType::Zone && a.side.object == b.side.object) return;
        if (a.layer != b.layer || (!a.side.net.empty() && a.side.net == b.side.net)) return;
        ++report.candidate_pairs;
        ClearanceQuery q;
        q.layer_idx = engine.layer_index(a.layer);
        q.net_a = engine.net_index(a.side.net);
        q.net_b = engine.net_index(b.side.net);
        q.type_a = a.type;
        q.type_b = b.type;
        q.layer_mask_a = a.mask;
        q.layer_mask_b = b.mask;
        q.pad_uuid_a = a.pad;
        q.pad_uuid_b = b.pad;
        q.footprint_ref_a = a.footprint;
        q.footprint_ref_b = b.footprint;
        q.segment_um = a.segment();
        q.segment_b_um = b.segment();
        if (!q.segment_um) q.point_um = Vec2{a.side.x_um, a.side.y_um};
        if (!q.segment_b_um) q.point_b_um = Vec2{b.side.x_um, b.side.y_um};
        const auto rule = engine.query_clearance(q);
        const double limit = std::max({rule.effective_um, a.zone_limit, b.zone_limit});
        const double actual = gap(a, b);
        if (selected && (a.side.net == selected->net || b.side.net == selected->net)) {
            if (rule.conflict) report.problems.push_back("Conflicting clearance rules.");
            auto& best = selected->minimum;
            const double floor = std::max(limit, selected->floor_um);
            if (!best || actual - floor < best->actual_um - best->limit_um) {
                const bool extra = floor > limit;
                best = ClearanceFinding{{a.side, b.side}, a.layer,
                    extra ? "preview" : limit > rule.effective_um ? "zone" : rule_source_kind_name(rule.source_kind),
                    extra ? "Selected gap" : limit > rule.effective_um ? "zone.clearance" : rule.source_name,
                    actual, floor};
            }
        }
        // The route verifier allows 1 nm of rounding. Touching always fails.
        if (actual > kZeroGap && actual >= limit - 0.001) return;
        const bool zone = limit > rule.effective_um;
        report.findings.push_back({{a.side, b.side}, a.layer,
                                   zone ? "zone" : rule_source_kind_name(rule.source_kind),
                                   zone ? "zone.clearance" : rule.source_name, actual, limit});
    }

    void finish() {
        std::ranges::sort(report.findings);
        for (std::size_t i = 0; i < report.findings.size(); ++i) {
            const auto& row = report.findings[i];
            for (const auto& side : row.sides) report.by_object[side.object].push_back(i);
            report.by_rule[{row.rule_kind, row.rule}].push_back(i);
        }
    }

public:
    Dependencies input;
    ClearanceReport report;

    explicit Check(const GuiSnapshot& snapshot)
        : design(design_of(snapshot)), pcb(read_kicad_pcb(design.board, UnknownBoardToken::Preserve)) {
        report.revision = snapshot.revision;
        dependencies();
        DruEngineConfig config;
        config.raw_dru_text = design.rules.value_or("");
        config.default_clearance_um = Board{}.default_clearance;
        engine = DruRuleEngine::compile(pcb, design.project ? parse_kicad_project_rules(*design.project)
                                                           : KiCadDesignRules{}, config);
        report.problems = engine.errors();
        reach = std::max(reach, engine.pair_clearance_bound_um());
        collect();
        if (!report.problems.empty()) input.indexed = false;
    }

    SiReport screen(const SiRules& paths) const {
        return screen_routed_si(pcb, paths);
    }

    void sweep(NetClearance& target, bool selected_only) {
        selected = &target;
        target.minimum.reset();
        if (!selected_only) return full(Cause::requested);
        for (const auto& a : items) {
            if (a.side.net != target.net) continue;
            for (const auto& b : items) {
                if (b.side.net == target.net) continue;
                if (b.side < a.side) measure(b, a);
                else measure(a, b);
            }
        }
        finish();
    }

    void full(Cause cause) {
        report.fallback = cause;
        for (std::size_t i = 0; i < items.size(); ++i)
            for (std::size_t j = i + 1; j < items.size(); ++j)
                measure(items[i], items[j]);
        finish();
    }

    void local(const Dependencies& old, const ClearanceReport& prior) {
        std::set<std::string> changed;
        for (const auto& [id, record] : old.copper) {
            const auto it = input.copper.find(id);
            if (it == input.copper.end() || it->second != record) changed.insert(id);
        }
        for (const auto& [id, record] : input.copper)
            if (!old.copper.contains(id)) changed.insert(id);

        // Invalidate all contacts of each old object, across its entire old span
        // and clearance halo. This also covers deletion and arbitrarily long moves.
        std::vector<bool> expired(prior.findings.size());
        for (const auto& id : changed) {
            const auto it = prior.by_object.find(id);
            if (it != prior.by_object.end())
                for (auto row : it->second) expired[row] = true;
        }
        for (std::size_t i = 0; i < prior.findings.size(); ++i)
            if (!expired[i]) report.findings.push_back(prior.findings[i]);

        std::vector<Box> boxes;
        std::vector<bool> dirty;
        for (const auto& item : items) {
            boxes.push_back(item.box);
            dirty.push_back(changed.contains(item.side.object));
        }
        detail::SpatialIndex index;
        index.build(boxes, 2000);
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!dirty[i]) continue;
            // Query all current neighbors, including those with no earlier fault.
            index.query(boxes[i].inflated(reach + kZeroGap), [&](int hit) {
                const auto j = static_cast<std::size_t>(hit);
                if (j == i || (dirty[j] && j < i)) return;
                measure(items[std::min(i, j)], items[std::max(i, j)]);
            });
        }
        finish();
    }
};

}  // namespace

bool ClearanceReport::agrees_with(const ClearanceReport& other) const {
    return revision == other.revision && problems == other.problems && findings == other.findings &&
           by_object == other.by_object && by_rule == other.by_rule;
}

ClearanceReport complete_clearance(const GuiSnapshot& snapshot) {
    Check check(snapshot);
    check.full(Cause::requested);
    return std::move(check.report);
}

ClearanceReport complete_clearance(const GuiSnapshot& snapshot, NetClearance& target, bool selected_only) {
    Check check(snapshot);
    check.sweep(target, selected_only);
    return std::move(check.report);
}

void ClearanceReport::verify(const GuiSnapshot& snapshot) {
    auto reference = complete_clearance(snapshot);
    if (!agrees_with(reference)) {
        reference.fallback = Cause::parity_mismatch;
        *this = std::move(reference);
    }
}

struct LocalClearance::Cache {
    Dependencies input;
    ClearanceReport report;
};

ClearanceReport LocalClearance::check(const GuiSnapshot& snapshot, ClearanceMode mode, const SiRules* paths) {
    if (paths && paths->revision != snapshot.revision)
        throw std::invalid_argument("The SI rules need the current board revision.");
    if (previous_ && snapshot.revision <= previous_->report.revision)
        throw std::invalid_argument("The clearance check needs a newer document revision.");
    Check current(snapshot);
    const Cause cause = previous_ ? current.input.compare(previous_->input)
                                 : current.input.indexed ? Cause::first_revision : Cause::incomplete_index;
    if (cause != Cause::none) {
        current.full(cause);
    } else {
        current.local(previous_->input, previous_->report);
        if (mode == ClearanceMode::compare_with_full) current.report.verify(snapshot);
    }
    // The clearance index cannot bound a change to an aggressor or a return path.
    // Check all constrained paths on the same copper. Cache only the geometry.
    auto cache = std::make_shared<Cache>(Cache{std::move(current.input), current.report});
    if (paths) current.report.si = current.screen(*paths);
    previous_ = std::move(cache);
    return std::move(current.report);
}

}  // namespace kr
