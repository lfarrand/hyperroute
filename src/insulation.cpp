// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/insulation.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#include "kr/audit_report.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/net_bounds.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Kind = detail::JsonValue::Kind;

[[noreturn]] void reject(const std::string& message) { throw std::invalid_argument(message); }

std::string read_text(const detail::JsonValue& value, const std::string& where) {
    if (value.kind != Kind::String || !detail::valid_name(value.str_val)) reject("Specify text for " + where + ".");
    return value.str_val;
}

// Keep the field empty for null. The user can thus show that a value is not known yet.
void read_field(InsulationRecord& r, const std::string& key, const detail::JsonValue& value,
                const std::string& where) {
    const bool given = value.kind != Kind::Null;
    auto number = [&](std::optional<double>& out) {
        if (!given) return;
        if (value.kind != Kind::Number || value.num_val <= 0) reject("Specify a positive number for " + where + ".");
        out = value.num_val;
    };
    auto text = [&](std::optional<std::string>& out, std::initializer_list<std::string_view> permitted = {}) {
        if (!given) return;
        out = read_text(value, where);
        if (permitted.size() && std::find(permitted.begin(), permitted.end(), *out) == permitted.end())
            reject("Unknown value '" + *out + "' for " + where + ".");
    };
    if (key == "working_voltage_v") number(r.working_voltage_v);
    else if (key == "peak_voltage_v") number(r.peak_voltage_v);
    else if (key == "insulation_type")
        text(r.insulation_type, {"functional", "basic", "supplementary", "double", "reinforced"});
    else if (key == "pollution_degree") {
        std::optional<double> degree;
        number(degree);
        if (!degree) return;
        if (*degree != 1 && *degree != 2 && *degree != 3 && *degree != 4)
            reject("Specify 1, 2, 3 or 4 for " + where + ".");
        r.pollution_degree = static_cast<int>(*degree);
    }
    else if (key == "material_group") text(r.material_group, {"I", "II", "IIIa", "IIIb"});
    else if (key == "standard") text(r.standard);
    else if (key == "edition") text(r.edition);
    else if (key == "supplied_by") text(r.supplied_by);
    else if (key == "min_clearance_mm") number(r.min_clearance_mm);
    else if (key == "min_creepage_mm") number(r.min_creepage_mm);
    else if (key == "min_slot_width_mm") number(r.min_slot_width_mm);
    else reject("Unknown key " + where + ".");
}

}  // namespace

std::vector<InsulationField> insulation_fields(const InsulationRecord& r) {
    auto number = [](const std::optional<double>& v) {
        return v ? std::optional<std::string>(net_bound_number(v)) : std::nullopt;
    };
    const auto degree = r.pollution_degree ? std::optional<std::string>(std::to_string(*r.pollution_degree))
                                           : std::nullopt;
    return {{"working_voltage_v", number(r.working_voltage_v), false, true},
            {"peak_voltage_v", number(r.peak_voltage_v), false, true},
            {"insulation_type", r.insulation_type, true, true},
            {"pollution_degree", degree, false, true},
            {"material_group", r.material_group, true, true},
            {"standard", r.standard, true, true},
            {"edition", r.edition, true, true},
            {"supplied_by", r.supplied_by, true, true},
            {"min_clearance_mm", number(r.min_clearance_mm), false, true},
            {"min_creepage_mm", number(r.min_creepage_mm), false, true},
            {"min_slot_width_mm", number(r.min_slot_width_mm), false, false}};
}

InsulationSpec parse_insulation_json(std::string_view text) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) reject(error);
    const auto& fields = root.obj_val;
    if (fields.size() != 3 || !fields.contains("schema_version") || !fields.contains("domains") ||
        !fields.contains("pairs") || fields.at("schema_version").kind != Kind::Number ||
        fields.at("schema_version").num_val != 1)
        reject("Specify only schema_version 1, domains and pairs.");

    InsulationSpec spec;
    std::set<std::string> names;
    for (const auto& [name, nets] : fields.at("domains").obj_val) {
        if (!detail::valid_name(name)) reject("Invalid domain name.");
        if (nets.arr_val.empty()) reject("Specify a list of nets for domain " + name + ".");
        auto& domain = spec.domains.emplace_back();
        domain.name = name;
        for (const auto& net : nets.arr_val) domain.nets.push_back(read_text(net, "a net of domain " + name));
        names.insert(name);
    }
    if (names.size() < 2) reject("Specify two or more domains.");
    if (fields.at("pairs").kind != Kind::Array) reject("Specify a list for pairs.");
    for (const auto& entry : fields.at("pairs").arr_val) {
        const auto between = entry.obj_val.find("between");
        if (between == entry.obj_val.end() || between->second.arr_val.size() != 2)
            reject("Specify two domains in 'between' for each pair.");
        InsulationPair pair;
        pair.a = read_text(between->second.arr_val[0], "between");
        pair.b = read_text(between->second.arr_val[1], "between");
        for (const auto& name : {pair.a, pair.b})
            if (!names.contains(name)) reject("Unknown domain " + name + ".");
        if (pair.a == pair.b) reject("A pair needs two different domains, not " + pair.a + " twice.");
        if (pair.b < pair.a) std::swap(pair.a, pair.b);
        const std::string label = pair.a + " / " + pair.b;
        for (const auto& [key, value] : entry.obj_val)
            if (key != "between") read_field(pair.record, key, value, label + " / " + key);
        const auto& r = pair.record;
        if (r.working_voltage_v && r.peak_voltage_v && *r.peak_voltage_v < *r.working_voltage_v)
            reject("The peak voltage is below the working voltage for " + label + ".");
        spec.pairs.push_back(std::move(pair));
    }
    return spec;
}

const char* insulation_result_name(InsulationResult result) {
    if (result == InsulationResult::Pass) return "pass";
    return result == InsulationResult::Fail ? "fail" : "unknown";
}

const char* insulation_finding_kind_name(InsulationFindingKind kind) {
    if (kind == InsulationFindingKind::ClearanceLow) return "insulation.clearance-low";
    if (kind == InsulationFindingKind::InputMissing) return "insulation.input-missing";
    if (kind == InsulationFindingKind::RecordConflict) return "insulation.record-conflict";
    return "insulation.not-measured";
}

int InsulationReport::count(InsulationResult result) const {
    return static_cast<int>(std::count_if(pairs.begin(), pairs.end(),
                                          [&](const auto& pair) { return pair.result == result; }));
}

namespace {

constexpr double unlimited = std::numeric_limits<double>::infinity();

struct Copper {
    Shape shape;
    Box box;            // Includes grow.
    double grow = 0;    // The stroke outside a zone fill polygon in an old board file.
    bool front = false;
    bool back = false;
    std::string label;
};

// One potential: a domain, a net without a domain, or one object without a net.
struct Group {
    std::string name;
    std::vector<Copper> items;
    Box box;
    std::vector<std::string> unmeasured;
};

std::string at_mm(Vec2 p) {
    // Add zero to change a negative zero to zero.
    auto mm = [](double um) { return net_bound_number(std::round(um) / 1000 + 0.0); };
    return " at (" + mm(p.x) + ", " + mm(p.y) + ") mm";
}

bool on_copper(const KiCadSExpr& node) {
    for (const char* key : {"layer", "layers"}) {
        const auto* layers = node.find(key);
        if (!layers) continue;
        for (std::size_t i = 1; i < layers->size(); ++i)
            if (layers->items[i].atom.ends_with(".Cu")) return true;
    }
    return false;
}

bool hidden(const KiCadSExpr& node) {
    const auto* hide = node.find("hide");
    if (hide) return hide->size() < 2 || hide->atom_at(1) == "yes";
    return std::any_of(node.items.begin(), node.items.end(),
                       [](const auto& item) { return !item.is_list && !item.quoted && item.atom == "hide"; });
}

// An unplated hole has copper only if the pad extends past the hole.
bool bare_hole(const KiCadPad& pad, const KiCadSExpr* node) {
    if (pad.pad_type != "np_thru_hole") return false;
    double w = pad.drill_um, h = pad.drill_um;
    const auto* drill = node ? node->find("drill") : nullptr;
    if (drill && drill->size() >= 3 && drill->atom_at(1) == "oval") {
        w = drill->number_at(2) * 1000;
        h = drill->size() >= 4 && !drill->items[3].is_list ? drill->number_at(3) * 1000 : w;
    }
    return pad.size_um.x <= w && pad.size_um.y <= h;
}

// Return no shape if this check cannot describe all the copper of the pad.
std::vector<Shape> pad_copper(const KiCadPad& pad, const KiCadSExpr* node) {
    if (pad.pad_shape != "custom") return detail::exact_pad_shapes(pad, node);
    const auto* primitives = node ? node->find("primitives") : nullptr;
    if (!primitives || pad.drill_offset_um.x != 0 || pad.drill_offset_um.y != 0) return {};
    for (std::size_t i = 1; i < primitives->size(); ++i) {
        const auto& item = primitives->items[i];
        auto has = [&](const char* key) {
            const auto* field = item.find(key);
            return field && field->size() >= 3;
        };
        if (item.head() == "gr_line" || item.head() == "gr_rect") {
            if (!has("start") || !has("end")) return {};
        } else if (item.head() == "gr_circle") {
            if (!has("center") || !has("end")) return {};
        } else {
            const auto* points = item.head() == "gr_poly" ? item.find("pts") : nullptr;
            if (!points || points->size() < 4) return {};
            for (std::size_t k = 1; k < points->size(); ++k)
                if (points->items[k].head() != "xy" || points->items[k].size() < 3) return {};
        }
    }
    KiCadPad anchor = pad;
    const auto* options = node->find("options");
    const auto* shape = options ? options->find("anchor") : nullptr;
    anchor.pad_shape = shape && shape->size() >= 2 && shape->atom_at(1) == "circle" ? "circle" : "rect";
    auto shapes = detail::exact_pad_shapes(anchor, node);
    if (shapes.empty()) return {};
    for (auto& s : detail::custom_pad_primitives(pad, *node)) shapes.push_back(std::move(s));
    return shapes;
}

// The bounding box can hide a NaN coordinate, because a comparison with NaN is false.
bool finite(const Shape& shape) {
    double sum = shape.a.x + shape.a.y + shape.b.x + shape.b.y + shape.r;
    for (const auto& p : shape.pts) sum += p.x + p.y;
    return std::isfinite(sum);
}

class CopperMap {
public:
    CopperMap(const KiCadPcb& pcb, const std::vector<std::string>& domains, std::map<std::string, std::size_t> owner)
        : owner_(std::move(owner)) {
        for (const auto& name : domains) groups.push_back({name, {}, {}, {}});
        read_footprints(pcb);
        for (const auto& s : pcb.segments) {
            if (s.width_um > 0) add(s.net_name, {Shape::capsule(s.start_um, s.end_um, s.width_um / 2)}, {s.layer},
                                    "track" + at_mm(s.start_um));
            else skip(s.net_name, "track" + at_mm(s.start_um));
        }
        for (const auto& arc : pcb.arcs) {
            std::vector<Shape> shapes;
            // The chords contain all the arc copper. The excess is less than 1 um.
            for (const auto& c : arc.chords(true))
                shapes.push_back(Shape::capsule(c.start_um, c.end_um, c.width_um / 2));
            add(arc.net_name, std::move(shapes), {arc.layer}, "arc" + at_mm(arc.start_um));
        }
        for (const auto& via : pcb.vias) {
            const auto label = "via" + at_mm(via.position_um);
            if (via.size_um > 0 && !via.span_layers.empty() && via.padstack_raw.empty())
                add(via.net_name, {Shape::circle(via.position_um, via.size_um / 2)}, via.span_layers, label);
            else skip(via.net_name, label);
        }
        read_zones(pcb);
        for (const auto& item : pcb.root.items) {
            const auto& head = item.head();
            if ((head.starts_with("gr_") || head == "dimension" || head == "image" || head == "table" ||
                 head == "target") && on_copper(item))
                skip({}, head);
        }
    }

    std::vector<Group> groups;  // The domains come first.

private:
    std::map<std::string, std::size_t> owner_;

    Group& group(const std::string& net) {
        if (net.empty()) return groups.emplace_back(Group{"no net", {}, {}, {}});
        const auto [it, added] = owner_.emplace(net, groups.size());
        if (added) groups.push_back({net, {}, {}, {}});
        return groups[it->second];
    }

    void skip(const std::string& net, std::string label) { group(net).unmeasured.push_back(std::move(label)); }

    void add(const std::string& net, std::vector<Shape> shapes, const std::vector<std::string>& layers,
             const std::string& label, double grow = 0) {
        auto& g = group(net);
        auto on = [&](const char* name) { return std::find(layers.begin(), layers.end(), name) != layers.end(); };
        const bool front = on("F.Cu"), back = on("B.Cu");
        const auto full = label + " on " + (layers.size() == 1 ? layers[0] : front && back ? "all faces" : "some layers");
        for (auto& shape : shapes) {
            const Box box = shape.bbox().inflated(grow);
            if (!finite(shape) || box.empty()) {
                g.unmeasured.push_back(full);
                return;
            }
            g.box.add(box);
            g.items.push_back({std::move(shape), box, grow, front, back, full});
        }
    }

    void read_footprints(const KiCadPcb& pcb) {
        for (const auto& fp : pcb.footprints) {
            const auto* node = fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()
                                   ? &pcb.root.items[fp.top_level_index] : nullptr;
            const auto nodes = node ? node->find_all("pad") : std::vector<const KiCadSExpr*>{};
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& pad = fp.pads[i];
                const auto* pad_node = i < nodes.size() ? nodes[i] : nullptr;
                if (pad.copper_layers.empty() || bare_hole(pad, pad_node)) continue;
                const auto label = "pad " + fp.reference + "-" + pad.pad_number;
                auto shapes = pad_copper(pad, pad_node);
                if (shapes.empty()) skip(pad.net_name, label);
                else add(pad.net_name, std::move(shapes), pad.copper_layers, label);
            }
            if (!node) continue;
            for (const auto& item : node->items) {
                const auto& head = item.head();
                const bool copper = head.starts_with("fp_") || head == "property" || head == "dimension" ||
                                    head == "image" || head == "table" || (head == "zone" && !item.find("keepout"));
                if (copper && on_copper(item) && !hidden(item)) skip({}, head + " of " + fp.reference);
            }
        }
    }

    void read_zones(const KiCadPcb& pcb) {
        for (const auto& zone : pcb.zones) {
            const bool copper = std::any_of(zone.layers.begin(), zone.layers.end(),
                                            [](const auto& layer) { return layer.ends_with(".Cu"); });
            if (zone.is_keepout || !copper) continue;
            const auto label = "zone " + (zone.name.empty() ? zone.net_name : zone.name);
            if (zone.filled_polygons.empty()) {
                skip(zone.net_name, label + " without a fill");
                continue;
            }
            // KiCad draws a stroke around the fill of an older file unless this field is "no".
            const auto* node = zone.top_level_index > 0 && zone.top_level_index < pcb.root.size()
                                   ? &pcb.root.items[zone.top_level_index] : nullptr;
            const auto* flag = node ? node->find("filled_areas_thickness") : nullptr;
            const bool stroke = pcb.format_version < 20250210 && !(flag && flag->size() >= 2 && flag->atom_at(1) == "no");
            const double grow = stroke ? std::max(0.0, zone.min_thickness_um / 2) : 0;
            for (const auto& fill : zone.filled_polygons)
                add(zone.net_name, {Shape::polygon(fill.pts_um)}, {fill.layer}, label, grow);
        }
    }
};

struct Gap {
    double um = unlimited;
    const Copper* a = nullptr;
    const Copper* b = nullptr;
};

double box_gap(const Box& a, const Box& b) {
    return norm({std::max({a.x0 - b.x1, b.x0 - a.x1, 0.0}), std::max({a.y0 - b.y1, b.y0 - a.y1, 0.0})});
}

// Improve best with the smallest gap in plan view. The first pair in file order wins a tie.
void min_gap(const Group& a, const Group& b, bool one_face, Gap& best) {
    if (a.items.empty() || b.items.empty() || box_gap(a.box, b.box) >= best.um) return;
    for (const auto& x : a.items) {
        if (box_gap(x.box, b.box) >= best.um) continue;
        for (const auto& y : b.items) {
            if (one_face && !(x.front && y.front) && !(x.back && y.back)) continue;
            if (box_gap(x.box, y.box) >= best.um) continue;
            const double gap = std::max(0.0, dist_shape_shape(x.shape, y.shape) - x.grow - y.grow);
            if (gap < best.um) best = {gap, &x, &y};
        }
    }
}

struct Bound {
    double direct_um = unlimited;
    double um = unlimited;
    std::vector<std::string> through;
};

// Find the shortest path in plan view over all layers (Dijkstra's algorithm).
// The path can cross copper that has no domain at no cost.
// No path through air or along a surface is shorter.
Bound lower_bound(const std::vector<Group>& groups, std::size_t domains, std::size_t a, std::size_t b) {
    Bound out;
    Gap direct;
    min_gap(groups[a], groups[b], false, direct);
    out.direct_um = out.um = direct.um;
    const std::size_t none = groups.size();
    std::vector<double> dist(groups.size(), unlimited);
    std::vector<std::size_t> from(groups.size(), none);
    std::vector<bool> done(groups.size());
    for (std::size_t i = domains; i < groups.size(); ++i) {
        Gap gap{out.um};
        min_gap(groups[a], groups[i], false, gap);
        if (gap.a) dist[i] = gap.um;
    }
    std::size_t last = none;
    for (;;) {
        std::size_t next = none;
        for (std::size_t i = domains; i < groups.size(); ++i)
            if (!done[i] && dist[i] < out.um && (next == none || dist[i] < dist[next])) next = i;
        if (next == none) break;
        done[next] = true;
        Gap end{out.um - dist[next]};
        min_gap(groups[next], groups[b], false, end);
        if (end.a) {
            out.um = dist[next] + end.um;
            last = next;
        }
        for (std::size_t i = domains; i < groups.size(); ++i) {
            if (done[i]) continue;
            Gap step{std::min(out.um, dist[i]) - dist[next]};
            min_gap(groups[next], groups[i], false, step);
            if (!step.a) continue;
            dist[i] = dist[next] + step.um;
            from[i] = next;
        }
    }
    for (; last != none; last = from[last]) out.through.push_back(groups[last].name);
    std::reverse(out.through.begin(), out.through.end());
    return out;
}

// Remove floating-point noise below one picometer. The KiCad grid is one nanometer.
double to_mm(double um) { return std::round(um * 1e6) / 1e9; }

std::string joined(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
    return out;
}

struct DomainFaults {
    std::vector<std::string> conflicts, missing;
};

}  // namespace

InsulationReport audit_insulation(const KiCadPcb& pcb, const InsulationSpec& spec) {
    InsulationReport report;
    const std::size_t count = spec.domains.size();
    std::map<std::string, std::size_t> owner;
    std::vector<DomainFaults> faults(count);
    std::vector<std::string> names;
    for (std::size_t d = 0; d < count; ++d) {
        const auto& domain = spec.domains[d];
        std::set<std::string> nets;
        for (const auto& pattern : domain.nets) {
            bool found = false;
            for (const auto& net : pcb.nets) {
                if (net.name.empty() || (net.name != pattern && !glob_match(pattern, net.name, true))) continue;
                found = true;
                nets.insert(net.name);
            }
            if (!found) faults[d].missing.push_back("No net matches '" + pattern + "' in domain " + domain.name + ".");
        }
        for (const auto& net : nets) {
            const auto [it, added] = owner.emplace(net, d);
            if (added) continue;
            const auto text = "Net " + net + " is in domains " + spec.domains[it->second].name + " and " + domain.name + ".";
            faults[it->second].conflicts.push_back(text);
            faults[d].conflicts.push_back(text);
        }
        names.push_back(domain.name);
        report.domains.push_back({domain.name, {nets.begin(), nets.end()}});
    }

    const CopperMap copper(pcb, names, owner);
    const auto& groups = copper.groups;
    std::vector<std::string> unmeasured_other;
    for (std::size_t i = count; i < groups.size(); ++i)
        unmeasured_other.insert(unmeasured_other.end(), groups[i].unmeasured.begin(), groups[i].unmeasured.end());

    for (std::size_t a = 0; a < count; ++a) {
        for (std::size_t b = a + 1; b < count; ++b) {
            auto& row = report.pairs.emplace_back();
            row.a = names[a];
            row.b = names[b];
            for (const auto& pair : spec.pairs)
                if (pair.a == row.a && pair.b == row.b) row.records.push_back(pair.record);

            // Compare the values that are given. The name of the person who supplied them can differ.
            std::map<std::string, std::string> first;
            std::set<std::string> missing, conflicts;
            for (const auto& record : row.records) {
                for (const auto& field : insulation_fields(record)) {
                    if (!field.value) {
                        if (field.required) missing.insert(field.name);
                    } else if (first.emplace(field.name, *field.value).first->second != *field.value &&
                               std::string_view(field.name) != "supplied_by") {
                        conflicts.insert(field.name);
                    }
                }
            }
            row.missing.assign(missing.begin(), missing.end());
            row.conflicts.assign(conflicts.begin(), conflicts.end());

            std::vector<std::string> conflict_text, missing_text, unmeasured = unmeasured_other;
            if (!row.conflicts.empty())
                conflict_text.push_back("The records disagree on " + joined(row.conflicts) + ".");
            if (row.records.empty()) missing_text.push_back("No record for this pair.");
            if (!row.missing.empty()) missing_text.push_back("Missing: " + joined(row.missing) + ".");
            std::vector<std::string> unmeasured_text;
            for (const std::size_t d : {a, b}) {
                conflict_text.insert(conflict_text.end(), faults[d].conflicts.begin(), faults[d].conflicts.end());
                missing_text.insert(missing_text.end(), faults[d].missing.begin(), faults[d].missing.end());
                unmeasured.insert(unmeasured.end(), groups[d].unmeasured.begin(), groups[d].unmeasured.end());
                if (groups[d].items.empty()) unmeasured_text.push_back("Domain " + names[d] + " has no measured copper.");
            }
            if (!unmeasured.empty())
                unmeasured_text.push_back("The check cannot measure " + std::to_string(unmeasured.size()) +
                                          " copper object(s). The first is " + unmeasured.front() + ".");

            Gap air;
            min_gap(groups[a], groups[b], true, air);
            if (air.a) {
                row.air_distance_mm = to_mm(air.um);
                row.air_between = {air.a->label, air.b->label};
            }
            const auto bound = lower_bound(groups, count, a, b);
            if (bound.um < unlimited) row.lower_bound_mm = to_mm(bound.um);
            row.bound_through = bound.through;

            const bool complete = !row.records.empty() && row.missing.empty() && row.conflicts.empty();
            row.result = InsulationResult::Pass;
            for (const bool creepage : {false, true}) {
                InsulationCheck check;
                check.requirement = creepage ? "creepage" : "clearance";
                if (complete)
                    check.required_mm = creepage ? row.records[0].min_creepage_mm : row.records[0].min_clearance_mm;
                auto unknown = [&](InsulationFindingKind kind, std::vector<std::string> reasons) {
                    check.finding = kind;
                    check.reasons = std::move(reasons);
                };
                const auto between = row.a + " and " + row.b;
                if (!conflict_text.empty()) {
                    unknown(InsulationFindingKind::RecordConflict, conflict_text);
                } else if (!missing_text.empty()) {
                    unknown(InsulationFindingKind::InputMissing, missing_text);
                } else if (!creepage && row.air_distance_mm && *row.air_distance_mm < *check.required_mm) {
                    check.result = InsulationResult::Fail;
                    check.finding = InsulationFindingKind::ClearanceLow;
                    check.reasons = {"The air distance from " + row.air_between[0] + " to " + row.air_between[1] +
                                     " is " + net_bound_number(row.air_distance_mm) + " mm."};
                } else if (!unmeasured_text.empty()) {
                    unknown(InsulationFindingKind::NotMeasured, unmeasured_text);
                } else if (*row.lower_bound_mm >= *check.required_mm) {
                    check.result = InsulationResult::Pass;
                } else if (to_mm(bound.direct_um) >= *check.required_mm) {
                    unknown(InsulationFindingKind::InputMissing,
                            {"Copper with no domain is between " + between + ": " + joined(row.bound_through) +
                             ". The path through it can be " + net_bound_number(row.lower_bound_mm) + " mm."});
                } else if (creepage) {
                    unknown(InsulationFindingKind::NotMeasured,
                            {"The distance between " + between + " in plan view is " +
                             net_bound_number(to_mm(bound.direct_um)) +
                             " mm. This check does not measure the path along the surface."});
                } else {
                    unknown(InsulationFindingKind::NotMeasured,
                            {"Copper of " + between + " on different layers or on an inner layer is " +
                             net_bound_number(to_mm(bound.direct_um)) +
                             " mm apart in plan view. This check does not measure that path."});
                }
                row.result = std::max(row.result, check.result);
                row.checks.push_back(std::move(check));
            }
        }
    }
    return report;
}

}  // namespace kr
