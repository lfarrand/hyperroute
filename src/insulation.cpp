// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/insulation.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "insulation_surface.hpp"
#include "router_surface.hpp"
#include "kr/audit_report.hpp"
#include "kr/layout_checks.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/net_bounds.hpp"
#include "kr/placement_io.hpp"
#include "board_shapes.hpp"
#include "strict_json.hpp"

namespace kr {
namespace detail {
InsulationConstruction read_insulation_construction(const JsonValue& value, const std::string& where);
}  // namespace detail
namespace {

using Kind = detail::JsonValue::Kind;

[[noreturn]] void reject(const std::string& message) { throw std::invalid_argument(message); }

std::string read_text(const detail::JsonValue& value, const std::string& where) {
    if (value.kind != Kind::String || !detail::valid_name(value.str_val)) reject("Specify text for " + where + ".");
    return value.str_val;
}

InsulationHardware read_hardware(const detail::JsonValue& entry, const std::set<std::string>& domains) {
    InsulationHardware h;
    auto dimension = [](const detail::JsonValue& value) {
        if (value.kind != Kind::Number || value.num_val <= 0 || !std::isfinite(value.num_val * 1000))
            reject("Specify a positive hardware dimension in mm.");
        return value.num_val;
    };
    for (const auto& [key, value] : entry.obj_val) {
        if (key == "name") h.name = read_text(value, key);
        else if (key == "reference") h.reference = read_text(value, key);
        else if (key == "hole") {
            if (!value.is_int || value.int_val < 1 || value.int_val > std::numeric_limits<int>::max())
                reject("Specify a positive hole number.");
            h.hole = static_cast<int>(value.int_val);
        } else if (key == "potential") {
            if (value.kind == Kind::Null) continue;
            h.potential = read_text(value, key);
            if (!domains.contains(h.potential)) reject("Unknown hardware potential " + h.potential + ".");
        } else if (key == "layer") {
            h.layer = read_text(value, key);
            if (h.layer != "F.Cu" && h.layer != "B.Cu") reject("Specify F.Cu or B.Cu for the hardware layer.");
        } else if (key == "position_tolerance_mm") {
            if (value.kind == Kind::Null) continue;
            if (value.kind != Kind::Number || value.num_val < 0 || !std::isfinite(value.num_val * 1000))
                reject("Specify a nonnegative position tolerance in mm.");
            h.position_tolerance_mm = value.num_val;
        } else if (key == "outline") {
            if (value.kind == Kind::Null) continue;
            const auto& shape = value.obj_val;
            if (shape.size() == 1 && shape.contains("diameter_mm")) {
                h.outline = "circle";
                h.size_mm.x = h.size_mm.y = dimension(shape.at("diameter_mm"));
            } else if (shape.size() == 2 && shape.contains("width_mm") && shape.contains("height_mm")) {
                h.outline = "rectangle";
                h.size_mm = {dimension(shape.at("width_mm")), dimension(shape.at("height_mm"))};
            } else reject("Specify diameter_mm or both width_mm and height_mm for the hardware outline.");
        } else reject("Unknown hardware key " + key + ".");
    }
    if (h.name.empty() || h.reference.empty()) reject("Specify a name and a reference for each hardware envelope.");
    return h;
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
    else if (key == "min_interlayer_clearance_mm") number(r.min_interlayer_clearance_mm);
    else if (key == "max_dielectric_field_kv_per_mm") number(r.max_dielectric_field_kv_per_mm);
    else if (key == "min_inner_clearance_mm") number(r.min_inner_clearance_mm);
    else if (key == "reduced_clearance_mm") number(r.reduced_clearance_mm);
    else if (key == "reduced_creepage_mm") number(r.reduced_creepage_mm);
    else if (key == "construction") r.construction = detail::read_insulation_construction(value, where);
    else reject("Unknown key " + where + ".");
}

}  // namespace

std::vector<InsulationField> insulation_fields(const InsulationRecord& r) {
    auto number = [](const std::optional<double>& v) {
        return v ? std::optional<std::string>(net_bound_number(v)) : std::nullopt;
    };
    const auto degree = r.pollution_degree ? std::optional<std::string>(std::to_string(*r.pollution_degree))
                                           : std::nullopt;
    std::vector<InsulationField> fields{{"working_voltage_v", number(r.working_voltage_v), false, true},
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
    if (r.min_interlayer_clearance_mm)
        fields.push_back({"min_interlayer_clearance_mm", number(r.min_interlayer_clearance_mm), false, false});
    if (r.max_dielectric_field_kv_per_mm)
        fields.push_back({"max_dielectric_field_kv_per_mm", number(r.max_dielectric_field_kv_per_mm), false, false});
    return fields;
}

InsulationSpec parse_insulation_json(std::string_view text) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) reject(error);
    if (root.kind != Kind::Object) reject("Specify only schema_version 1, domains and pairs.");
    const auto& fields = root.obj_val;
    if (!fields.contains("schema_version") || !fields.contains("domains") || !fields.contains("pairs") ||
        fields.at("schema_version").kind != Kind::Number || fields.at("schema_version").num_val != 1)
        reject("Specify only schema_version 1, domains and pairs.");
    for (const auto& [key, _] : fields)
        if (key != "schema_version" && key != "domains" && key != "pairs" && key != "construction" && key != "hardware")
            reject("Specify only schema_version 1, domains and pairs.");

    InsulationSpec spec;
    if (fields.contains("construction"))
        spec.construction = detail::read_insulation_construction(fields.at("construction"), "construction");
    std::set<std::string> names;
    for (const auto& [name, nets] : fields.at("domains").obj_val) {
        if (!detail::valid_name(name)) reject("Invalid domain name.");
        if (nets.kind != Kind::Array) reject("Specify a list of nets for domain " + name + ".");
        auto& domain = spec.domains.emplace_back();
        domain.name = name;
        for (const auto& net : nets.arr_val) domain.nets.push_back(read_text(net, "a net of domain " + name));
        names.insert(name);
    }
    if (names.size() < 2) reject("Specify two or more domains.");
    std::set<std::string> hardware_domains, hardware_names;
    if (fields.contains("hardware")) {
        const auto& hardware = fields.at("hardware");
        if (hardware.kind != Kind::Array) reject("Specify a list for hardware.");
        for (const auto& entry : hardware.arr_val) {
            auto h = read_hardware(entry, names);
            if (!hardware_names.insert(h.name).second) reject("Duplicate hardware name " + h.name + ".");
            hardware_domains.insert(h.potential);
            spec.hardware.push_back(std::move(h));
        }
    }
    for (const auto& domain : spec.domains)
        if (domain.nets.empty() && !hardware_domains.contains(domain.name))
            reject("Specify nets or hardware for domain " + domain.name + ".");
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
        if (r.min_clearance_mm && r.reduced_clearance_mm && *r.reduced_clearance_mm >= *r.min_clearance_mm)
            reject("The reduced clearance must be less than min_clearance_mm for " + label + ".");
        if (r.min_creepage_mm && r.reduced_creepage_mm && *r.reduced_creepage_mm >= *r.min_creepage_mm)
            reject("The reduced creepage must be less than min_creepage_mm for " + label + ".");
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
    if (kind == InsulationFindingKind::CreepageLow) return "insulation.creepage-low";
    if (kind == InsulationFindingKind::InnerClearanceLow) return "insulation.inner-clearance-low";
    if (kind == InsulationFindingKind::InterlayerClearanceLow) return "insulation.interlayer-clearance-low";
    if (kind == InsulationFindingKind::DielectricFieldHigh) return "insulation.dielectric-field-high";
    if (kind == InsulationFindingKind::InputMissing) return "insulation.input-missing";
    if (kind == InsulationFindingKind::RecordConflict) return "insulation.record-conflict";
    if (kind == InsulationFindingKind::UnqualifiedCoating) return "insulation.unqualified-coating";
    return "insulation.not-measured";
}

int InsulationReport::count(InsulationResult result) const {
    return static_cast<int>(std::count_if(pairs.begin(), pairs.end(),
                                          [&](const auto& pair) { return pair.result == result; }));
}

int InsulationReport::count_reduced_applied() const {
    int total = 0;
    for (const auto& pair : pairs)
        for (const auto& check : pair.checks)
            if (check.reduced_applied) ++total;
    return total;
}

int InsulationReport::count_unqualified_coating() const {
    int total = 0;
    for (const auto& pair : pairs)
        for (const auto& check : pair.checks)
            if (check.finding == InsulationFindingKind::UnqualifiedCoating) ++total;
    return total;
}

namespace {

constexpr double unlimited = std::numeric_limits<double>::infinity();

using Copper = detail::SurfaceCopper;

using Group = detail::CopperGroup;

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

// Only a text item can be hidden. The "hide" field of a barcode hides only its text.
bool hidden(const KiCadSExpr& node) {
    if (node.head() != "fp_text" && node.head() != "property") return false;
    const auto* hide = node.find("hide");
    if (hide) return hide->size() < 2 || hide->atom_at(1) == "yes";
    // The first three items are the head, the type or name, and the text.
    for (std::size_t i = 3; i < node.size(); ++i)
        if (!node.items[i].is_list && !node.items[i].quoted && node.items[i].atom == "hide") return true;
    return false;
}

const KiCadSExpr* board_record(const KiCadPcb& pcb, std::size_t index) {
    return index > 0 && index < pcb.root.size() ? &pcb.root.items[index] : nullptr;
}

// The board reader uses zero or a default if one of these fields is absent or is not a number.
bool has_number(const KiCadSExpr* field, std::size_t index) {
    if (!field || field->size() <= index || field->items[index].is_list) return false;
    const auto& text = field->items[index].atom;
    double value = 0;
    const auto [end, error] = kr::from_chars_double(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() && std::isfinite(value);
}

bool has_point(const KiCadSExpr* record, const char* key) {
    return !record || (has_number(record->find(key), 1) && has_number(record->find(key), 2));
}

bool has_placement(const KiCadSExpr* record) {
    return has_point(record, "at") && (!record || record->find("at")->size() < 4 || has_number(record->find("at"), 3));
}

struct Hole {
    Vec2 size_um;
    bool oval = false;
};

std::optional<Hole> pad_hole(const KiCadPad& pad, const KiCadSExpr* node) {
    Hole hole{{pad.drill_um, pad.drill_um}};
    if (const auto* drill = node ? node->find("drill") : nullptr) {
        hole.oval = drill->size() >= 2 && drill->atom_at(1) == "oval";
        const std::size_t x = hole.oval ? 2 : 1;
        if (!has_number(drill, x)) return std::nullopt;
        hole.size_um.x = hole.size_um.y = drill->number_at(x) * 1000;
        if (drill->size() > x + 1 && !drill->items[x + 1].is_list) {
            if (!hole.oval || !has_number(drill, x + 1)) return std::nullopt;
            hole.size_um.y = drill->number_at(x + 1) * 1000;
        }
    }
    if (!(hole.size_um.x > 0) || !(hole.size_um.y > 0)) return std::nullopt;
    return hole;
}

// KiCad 10 removes the copper of an unplated pad only under these conditions (PAD::FlashLayer).
bool bare_hole(const KiCadPad& pad, const std::optional<Hole>& hole) {
    return pad.pad_type == "np_thru_hole" && hole && pad.pad_shape == (hole->oval ? "oval" : "circle") &&
           pad.drill_offset_um.x == 0 && pad.drill_offset_um.y == 0 && hole->size_um.x >= pad.size_um.x &&
           hole->size_um.y >= pad.size_um.y;
}

}  // namespace

std::vector<Shape> detail::checked_pad_copper(const KiCadPad& pad, const KiCadSExpr* node) {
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
            const auto *center = item.find("center"), *end = item.find("end");
            if (center->number_at(1) == end->number_at(1) && center->number_at(2) == end->number_at(2)) return {};
        } else {
            const auto* points = item.head() == "gr_poly" ? item.find("pts") : nullptr;
            if (!points || points->size() < 4) return {};
            for (std::size_t k = 1; k < points->size(); ++k)
                if (points->items[k].head() != "xy" || points->items[k].size() < 3) return {};
        }
        // A line has no copper without a width. The width of the other items can be zero.
        const auto* stroke = item.find("stroke");
        const auto* width = stroke ? stroke->find("width") : item.find("width");
        if (!has_number(width, 1) || width->number_at(1) < 0 ||
            (item.head() == "gr_line" && width->number_at(1) == 0))
            return {};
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

namespace {
// The bounding box can hide a NaN coordinate, because a comparison with NaN is false.
bool finite(const Shape& shape) {
    double sum = shape.a.x + shape.a.y + shape.b.x + shape.b.y + shape.r;
    for (const auto& p : shape.pts) sum += p.x + p.y;
    return std::isfinite(sum);
}

bool supported_drawing(const KiCadSExpr& item) {
    const std::string_view head = item.head();
    if (!head.starts_with("gr_") && !head.starts_with("fp_")) return false;
    const auto kind = head.substr(3);
    return kind == "line" || kind == "rect" || kind == "poly" || kind == "arc";
}

// Straight chamfers replace only the selected corners. A disk at each remaining
// round corner completes the polygon between the tangent points.
std::vector<Shape> shaped_pad(const KiCadPad& pad, const KiCadSExpr& node) {
    if (node.find("padstack") || !has_point(&node, "size") || !(pad.size_um.x > 0 && pad.size_um.y > 0))
        return {};
    if (pad.pad_shape == "trapezoid") {
        if (!has_point(&node, "rect_delta") || node.find("chamfer")) return {};
        const auto& delta = *node.find("rect_delta");
        const double dx = delta.number_at(1) * 1000, dy = delta.number_at(2) * 1000;
        if (std::abs(dx) >= pad.size_um.y || std::abs(dy) >= pad.size_um.x || (dx != 0 && dy != 0)) return {};
        return {detail::trapezoid_pad_shape(pad, &node)};
    }

    const auto* corners = node.find("chamfer");
    const auto* ratio = node.find("chamfer_ratio");
    const auto* round = node.find("roundrect_rratio");
    if (!corners || corners->size() < 2 || !has_number(ratio, 1) ||
        (round && !has_number(round, 1))) return {};
    const double side = std::min(pad.size_um.x, pad.size_um.y);
    const double cut = side * ratio->number_at(1);
    const double radius = round ? side * round->number_at(1) : 0;
    if (!(cut > 0 && cut <= side / 2 && radius >= 0 && radius <= side / 2)) return {};
    std::set<std::string> selected;
    for (std::size_t i = 1; i < corners->size(); ++i) selected.insert(corners->items[i].atom);
    const double x = pad.size_um.x / 2, y = pad.size_um.y / 2;
    const auto world = [&](Vec2 p) { return pad.position_um + rotate(p + pad.drill_offset_um, -pad.rotation_deg); };
    std::vector<Shape> shapes;
    std::vector<Vec2> polygon;
    auto corner = [&](const char* name, Vec2 p, Vec2 before, Vec2 after) {
        const bool bevel = selected.erase(name) != 0;
        const double inset = bevel ? cut : radius;
        polygon.push_back(world(p + before * inset));
        if (inset > 0) polygon.push_back(world(p + after * inset));
        if (!bevel && radius > 0)
            shapes.push_back(Shape::circle(world(p + (before + after) * radius), radius));
    };
    corner("top_left", {-x, -y}, {0, 1}, {1, 0});
    corner("top_right", {x, -y}, {-1, 0}, {0, 1});
    corner("bottom_right", {x, y}, {0, -1}, {-1, 0});
    corner("bottom_left", {-x, y}, {1, 0}, {0, -1});
    // A full disk must not project past an adjacent chamfer.
    if (!selected.empty() || (!shapes.empty() && radius * std::sqrt(2.0) > side - cut)) return {};
    shapes.push_back(Shape::polygon(std::move(polygon)));
    return shapes;
}

class CopperMap {
public:
    CopperMap(const KiCadPcb& pcb, const std::vector<std::string>& domains, std::map<std::string, std::size_t> owner,
              bool check_z)
        : interlayer(check_z ? domains.size() : 0), owner_(std::move(owner)) {
        for (const auto& name : domains) groups.push_back({"domain " + name, {}, {}, {}});
        read_footprints(pcb);
        for (const auto& s : pcb.segments) {
            const auto label = "track" + at_mm(s.start_um);
            const auto* node = board_record(pcb, s.top_level_index);
            if (s.width_um > 0 && has_point(node, "start") && has_point(node, "end"))
                add(s, {Shape::capsule(s.start_um, s.end_um, s.width_um / 2)}, {s.layer}, label);
            else skip(s, label);
        }
        for (const auto& arc : pcb.arcs) {
            const auto label = "arc" + at_mm(arc.start_um);
            const Vec2 first = arc.mid_um - arc.start_um, second = arc.end_um - arc.mid_um;
            const double turn = cross(first, second);
            // Three points on one line, with the middle point not between the ends, give no arc.
            if (!(arc.width_um > 0) || !std::isfinite(turn) || (turn == 0 && dot(first, second) < 0)) {
                skip(arc, label);
                continue;
            }
            std::vector<Shape> shapes;
            // The chords contain all the arc copper. The excess is less than 1 um.
            for (const auto& c : arc.chords(true))
                shapes.push_back(Shape::capsule(c.start_um, c.end_um, c.width_um / 2));
            add(arc, std::move(shapes), {arc.layer}, label);
        }
        for (const auto& via : pcb.vias) {
            const auto label = "via" + at_mm(via.position_um);
            // The plated hole is copper also if it is larger than the via pad.
            if (via.size_um > 0 && via.drill_um > 0 && !via.span_layers.empty() && via.padstack_raw.empty() &&
                has_point(board_record(pcb, via.top_level_index), "at"))
                add(via, {Shape::circle(via.position_um, std::max(via.size_um, via.drill_um) / 2)}, via.span_layers,
                    label);
            else skip(via, label);
        }
        read_zones(pcb);
        for (const auto& item : pcb.root.items)
            if (!is_one_of(item, {"segment", "arc", "via", "zone", "footprint", "module", "generated"}) &&
                on_copper(item))
                read_drawing(pcb, item, nullptr);
        const auto* setup = pcb.root.find("setup");
        const auto* stackup = setup ? setup->find("stackup") : nullptr;
        const auto* plating = stackup ? stackup->find("edge_plating") : nullptr;
        if (plating && !(plating->size() >= 2 && plating->atom_at(1) == "no")) skip_drawing("plating of the board edge");
    }

    std::vector<std::vector<detail::InterlayerCopper>> interlayer;
    std::vector<Group> groups;  // The domains come first.

private:
    std::map<std::string, std::size_t> owner_;

    static bool is_one_of(const KiCadSExpr& item, std::initializer_list<std::string_view> heads) {
        return std::find(heads.begin(), heads.end(), item.head()) != heads.end();
    }

    Group& group(const std::string& net, const std::string& label) {
        if (net.empty()) return groups.emplace_back(Group{label + " with no net", {}, {}, {}});
        const auto [it, added] = owner_.emplace(net, groups.size());
        if (added) groups.push_back({"net " + net, {}, {}, {}});
        return groups[it->second];
    }

    void skip_drawing(const std::string& label) { group({}, label).unmeasured.push_back(label); }

    template <class Item>
    void skip(const Item& item, const std::string& label) {
        group(item.net_name, label).unmeasured.push_back(label);
    }

    template <class Item>
    void add(const Item& item, std::vector<Shape> shapes, const std::vector<std::string>& layers,
             const std::string& label, double grow = 0) {
        // The board has no name for this net number. The copper can thus be a part of each domain.
        if (item.net_name.empty() && item.net_id > 0) return skip(item, label + " on an unknown net");
        if (shapes.empty()) return skip(item, label);
        auto& g = group(item.net_name, label);
        const auto index = static_cast<std::size_t>(&g - groups.data());
        if (index < interlayer.size()) {
            auto& object = interlayer[index].emplace_back();
            object.layers = layers;
            if constexpr (std::is_same_v<Item, KiCadArc>) {
                if (item.width_um > 0)
                    object.arc = {item.start_um, item.mid_um, item.end_um, item.width_um / 2};
            }
            if (!object.arc && grow == 0) object.solids = shapes;
            if constexpr (std::is_same_v<Item, KiCadVia>) {
                object.barrel = true;
                object.solids.front().holes.push_back(Shape::circle(item.position_um, item.drill_um / 2));
            }
            if constexpr (std::is_same_v<Item, KiCadPad>) {
                object.barrel = item.pad_type == "thru_hole";
                if (const auto hole = item.hole_shape_world())
                    for (auto& solid : object.solids) solid.holes.push_back(*hole);
            }
        }
        auto on = [&](const char* name) { return std::find(layers.begin(), layers.end(), name) != layers.end(); };
        const bool front = on("F.Cu"), back = on("B.Cu");
        std::vector<std::string> inner_layers;
        for (const auto& layer : layers)
            if (layer.ends_with(".Cu") && layer != "F.Cu" && layer != "B.Cu" &&
                std::find(inner_layers.begin(), inner_layers.end(), layer) == inner_layers.end())
                inner_layers.push_back(layer);
        const auto full = label + " on " + (layers.size() == 1 ? layers[0] : front && back ? "all faces" : "some layers");
        for (auto& shape : shapes) {
            const Box box = shape.bbox().inflated(grow);
            if (!finite(shape) || box.empty()) {
                g.unmeasured.push_back(full);
                return;
            }
            g.box.add(box);
            g.items.push_back({std::move(shape), box, grow, front, back, inner_layers, full});
        }
    }

    void read_pad(const KiCadPad& pad, const KiCadSExpr* node, bool placed, const std::string& label) {
        const bool plated = pad.pad_type == "thru_hole";
        if (pad.copper_layers.empty()) {
            // The pad can be an opening in the mask or the paste.
            if (plated || !node || !node->find("layers") || on_copper(*node)) skip(pad, label);
            return;
        }
        const auto hole = pad_hole(pad, node);
        if (!placed || !has_placement(node) || (plated && !hole)) return skip(pad, label);
        if (bare_hole(pad, hole)) return;
        const bool shaped = pad.pad_shape == "trapezoid" || pad.pad_shape == "chamfered" ||
                            (pad.pad_shape == "roundrect" && node && node->find("chamfer"));
        auto shapes = shaped && node ? shaped_pad(pad, *node) : detail::checked_pad_copper(pad, node);
        if (plated && !shapes.empty() &&
            (pad.drill_offset_um.x != 0 || pad.drill_offset_um.y != 0 || hole->size_um.x > pad.size_um.x ||
             hole->size_um.y > pad.size_um.y)) {
            // The plated hole can extend past the pad.
            KiCadPad barrel = pad;
            barrel.pad_shape = "oval";
            barrel.size_um = hole->size_um;
            barrel.drill_offset_um = {};
            shapes.push_back(barrel.copper_shape_world());
        }
        add(pad, std::move(shapes), pad.copper_layers, label);
    }

    void read_drawing(const KiCadPcb& pcb, const KiCadSExpr& item, const KiCadFootprint* fp) {
        const auto label = item.head() + (fp ? " of " + fp->reference : "");
        const auto* layer = item.find("layer");
        const auto* stroke = item.find("stroke");
        const auto* width = (stroke ? stroke : &item)->find("width");
        if (!supported_drawing(item) || !layer || layer->size() != 2 || layer->items[1].is_list ||
            (fp && !has_placement(board_record(pcb, fp->top_level_index))) ||
            (width && (!has_number(width, 1) || width->number_at(1) < 0))) return skip_drawing(label);
        const auto& name = layer->atom_at(1);
        const auto layers = name == "*.Cu" ? pcb.copper_layer_names() :
                            name == "F&B.Cu" ? std::vector<std::string>{"F.Cu", "B.Cu"} :
                                               std::vector<std::string>{name};
        if (layers.empty() || !name.ends_with(".Cu")) return skip_drawing(label);

        KiCadArc drawing;
        if (const auto* net = item.find("net")) {
            if (net->size() < 2 || net->items[1].is_list) return skip_drawing(label);
            if (net->items[1].quoted) drawing.net_name = net->atom_at(1);
            else {
                const auto& id = net->atom_at(1);
                const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), drawing.net_id);
                if (error != std::errc{} || end != id.data() + id.size() || drawing.net_id < 0)
                    return skip_drawing(label);
                if (const auto* found = pcb.find_net_by_id(drawing.net_id)) drawing.net_name = found->name;
            }
        }
        std::vector<Shape> shapes;
        if (item.head().ends_with("_arc")) {
            const auto* type = stroke ? stroke->find("type") : nullptr;
            const bool solid = !type || (type->size() == 2 && (type->atom_at(1) == "solid" ||
                                                                type->atom_at(1) == "default"));
            if (!solid || !width || width->number_at(1) <= 0 || !has_point(&item, "start") ||
                !has_point(&item, "mid") || !has_point(&item, "end")) return skip_drawing(label);
            auto point = [&](const char* key) {
                const auto& field = *item.find(key);
                const Vec2 p{field.number_at(1) * 1000, field.number_at(2) * 1000};
                return fp ? fp->position_um + rotate(p, -fp->rotation_deg) : p;
            };
            drawing.start_um = point("start");
            drawing.mid_um = point("mid");
            drawing.end_um = point("end");
            drawing.width_um = width->number_at(1) * 1000;
            const double turn = cross(drawing.mid_um - drawing.start_um, drawing.end_um - drawing.mid_um);
            if (!std::isfinite(turn) || turn == 0) return skip_drawing(label);
            for (const auto& c : drawing.chords(true))
                shapes.push_back(Shape::capsule(c.start_um, c.end_um, c.width_um / 2));
        } else if (!detail::copper_graphic_shapes(item, fp, shapes)) return skip_drawing(label);
        add(drawing, std::move(shapes), layers, label);
    }

    void read_footprints(const KiCadPcb& pcb) {
        for (const auto& fp : pcb.footprints) {
            const auto* node = board_record(pcb, fp.top_level_index);
            std::vector<const KiCadSExpr*> nodes;
            if (node) {
                for (const auto* pad : node->find_all("pad")) {
                    if (pad->size() >= 4) nodes.push_back(pad);
                    else skip_drawing("incomplete pad of " + fp.reference);  // The board reader ignores this pad.
                }
            }
            for (std::size_t i = 0; i < fp.pads.size(); ++i)
                read_pad(fp.pads[i], i < nodes.size() ? nodes[i] : nullptr, has_placement(node),
                         "pad " + fp.reference + "-" + fp.pads[i].pad_number);
            if (!node) continue;
            for (const auto& item : node->items) {
                const bool other = is_one_of(item, {"pad", "stackup"}) || (item.head() == "zone" && item.find("keepout"));
                if (!other && on_copper(item) && !hidden(item)) read_drawing(pcb, item, &fp);
            }
        }
    }

    void read_zones(const KiCadPcb& pcb) {
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout) continue;
            const auto* node = board_record(pcb, zone.top_level_index);
            const auto label = "zone " + (zone.name.empty() ? zone.net_name : zone.name);
            std::vector<std::string> layers;
            for (const auto& layer : zone.layers)
                if (layer.ends_with(".Cu")) layers.push_back(layer);
            if (layers.empty()) {
                if (node && (on_copper(*node) || (!node->find("layer") && !node->find("layers"))))
                    skip(zone, label + " without a known layer");
                continue;
            }
            for (const auto& layer : layers)
                if (std::none_of(zone.filled_polygons.begin(), zone.filled_polygons.end(),
                                 [&](const auto& fill) { return fill.layer == layer; }))
                    skip(zone, label + " without a fill on " + layer);
            // KiCad draws a stroke around the fill of an older file unless this field is "no".
            const auto* flag = node ? node->find("filled_areas_thickness") : nullptr;
            const bool stroke = pcb.format_version < 20250210 && !(flag && flag->size() >= 2 && flag->atom_at(1) == "no");
            if (node && !complete_fill(*node, stroke)) skip(zone, label + " with an incomplete fill");
            const double grow = stroke ? std::max(0.0, zone.min_thickness_um / 2) : 0;
            for (const auto& fill : zone.filled_polygons)
                add(zone, {Shape::polygon(fill.pts_um)}, {fill.layer}, label, grow);
        }
    }

    // The board reader ignores each part of a fill that is not a point.
    static bool complete_fill(const KiCadSExpr& zone, bool stroke) {
        if (zone.find("fill_segments")) return false;
        const auto* thickness = zone.find("min_thickness");
        if (stroke && (!has_number(thickness, 1) || thickness->number_at(1) < 0)) return false;
        for (const auto* fill : zone.find_all("filled_polygon")) {
            const auto* points = fill->find("pts");
            if (!points || points->size() < 4) return false;
            for (std::size_t i = 1; i < points->size(); ++i)
                if (points->items[i].head() != "xy" || points->items[i].size() < 3) return false;
        }
        return true;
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

void min_gap_on_layer(const Group& a, const Group& b, std::string_view layer, Gap& best) {
    if (a.items.empty() || b.items.empty() || box_gap(a.box, b.box) >= best.um) return;
    for (const auto& x : a.items) {
        if (!x.on_layer(layer) || box_gap(x.box, b.box) >= best.um) continue;
        for (const auto& y : b.items) {
            if (!y.on_layer(layer) || box_gap(x.box, y.box) >= best.um) continue;
            const double gap = std::max(0.0, dist_shape_shape(x.shape, y.shape) - x.grow - y.grow);
            if (gap < best.um) best = {gap, &x, &y};
        }
    }
}

void min_gap_inner(const Group& a, const Group& b, Gap& best) {
    if (a.items.empty() || b.items.empty() || box_gap(a.box, b.box) >= best.um) return;
    for (const auto& x : a.items) {
        if (x.inner_layers.empty() || box_gap(x.box, b.box) >= best.um) continue;
        for (const auto& y : b.items) {
            if (y.inner_layers.empty() || box_gap(x.box, y.box) >= best.um) continue;
            const double gap = std::max(0.0, dist_shape_shape(x.shape, y.shape) - x.grow - y.grow);
            if (gap < best.um) best = {gap, &x, &y};
        }
    }
}

bool has_inner_copper(const Group& g) {
    return std::any_of(g.items.begin(), g.items.end(), [](const Copper& item) { return !item.inner_layers.empty(); });
}

struct Bound {
    double direct_um = unlimited;
    double um = unlimited;
    std::vector<std::string> through;
    double indirect_um = unlimited;
    std::vector<std::string> indirect_through;
};

// Find the shortest path in plan view over all layers (Dijkstra's algorithm).
// Computes both the overall lower bound (allowing the direct edge) and the shortest
// indirect path passing through at least one other copper group k != a, b.
// The path can cross all other copper at no cost, also the copper of the other domains.
// No path through air or along a surface is shorter.
Bound lower_bound(const std::vector<Group>& groups, std::size_t a, std::size_t b, bool inner_only = false) {
    auto measure = [&](const Group& x, const Group& y, Gap& best) {
        if (inner_only) min_gap_inner(x, y, best);
        else min_gap(x, y, false, best);
    };
    Bound out;
    Gap direct;
    measure(groups[a], groups[b], direct);
    out.direct_um = direct.um;

    const std::size_t none = groups.size();
    std::vector<double> dist(groups.size(), unlimited);
    std::vector<std::size_t> from(groups.size(), none);
    std::vector<bool> done(groups.size());
    done[a] = done[b] = true;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (done[i]) continue;
        Gap gap;
        measure(groups[a], groups[i], gap);
        if (gap.a) dist[i] = gap.um;
    }
    std::size_t last = none;
    for (;;) {
        std::size_t next = none;
        for (std::size_t i = 0; i < groups.size(); ++i)
            if (!done[i] && dist[i] < out.indirect_um && (next == none || dist[i] < dist[next])) next = i;
        if (next == none) break;
        done[next] = true;
        Gap end{out.indirect_um - dist[next]};
        measure(groups[next], groups[b], end);
        if (end.a) {
            out.indirect_um = dist[next] + end.um;
            last = next;
        }
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (done[i]) continue;
            Gap step{std::min(out.indirect_um, dist[i]) - dist[next]};
            measure(groups[next], groups[i], step);
            if (!step.a) continue;
            dist[i] = dist[next] + step.um;
            from[i] = next;
        }
    }
    for (; last != none; last = from[last]) out.indirect_through.push_back(groups[last].name);
    std::reverse(out.indirect_through.begin(), out.indirect_through.end());

    if (out.indirect_um < out.direct_um) {
        out.um = out.indirect_um;
        out.through = out.indirect_through;
    } else {
        out.um = out.direct_um;
    }
    return out;
}

// Smallest plan-view gap involving at least one inner-layer copper item.
double inner_direct_gap(const Group& a, const Group& b) {
    double best = unlimited;
    if (a.items.empty() || b.items.empty() || box_gap(a.box, b.box) >= best) return best;
    for (const auto& x : a.items) {
        if (box_gap(x.box, b.box) >= best) continue;
        for (const auto& y : b.items) {
            if ((x.front || x.back) && (y.front || y.back)) continue;
            if (box_gap(x.box, y.box) >= best) continue;
            const double gap = std::max(0.0, dist_shape_shape(x.shape, y.shape) - x.grow - y.grow);
            if (gap < best) best = gap;
        }
    }
    return best;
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

// Keep each conductor with its domain. A conductor with no potential can shorten
// the path between any two domains. Give it a separate group for the path bound.
void add_hardware(const KiCadPcb& pcb, const InsulationSpec& spec, InsulationReport& report,
                  std::vector<Group>& groups) {
    const auto placement = extract_placement_board(pcb);
    std::map<std::string, int> references;
    for (const auto& part : placement.parts) ++references[part.reference];
    std::set<std::string> matched;
    for (const auto& part : placement.parts) {
        const auto* node = board_record(pcb, part.top_level_index);
        auto attach = [&](int hole, Vec2 center, bool required, bool placed) {
            const auto target = part.reference + (hole ? " hole " + std::to_string(hole) : " body");
            bool found = false;
            for (const auto& h : spec.hardware) {
                if (h.reference != part.reference || h.hole != hole) continue;
                matched.insert(h.name);
                found = true;
                const auto label = h.name + " (" + target + ")";
                if (references[part.reference] != 1 || !placed || !has_placement(node)) {
                    report.hardware_unknown.push_back("No unique position for " + label + ".");
                    continue;
                }
                if (h.outline.empty() || h.layer.empty() || !h.position_tolerance_mm) {
                    report.hardware_unknown.push_back("Supply the outline, layer and position tolerance for " + label + ".");
                    continue;
                }
                report.envelopes.push_back({h, center, part.angle_deg});
                const Vec2 half = h.size_mm * 500;
                Shape shape = Shape::circle(center, half.x);
                if (h.outline == "rectangle") {
                    std::vector<Vec2> corners;
                    for (Vec2 p : {Vec2{-half.x, -half.y}, Vec2{half.x, -half.y}, half, Vec2{-half.x, half.y}})
                        corners.push_back(center + rotate(p, -part.angle_deg));
                    shape = Shape::polygon(std::move(corners));
                }
                const double grow = *h.position_tolerance_mm * 1000;
                const auto box = shape.bbox().inflated(grow);
                const auto domain = std::find_if(spec.domains.begin(), spec.domains.end(),
                    [&](const InsulationDomain& d) { return d.name == h.potential; });
                if (domain == spec.domains.end()) {
                    report.hardware_unknown.push_back("The potential of " + label + " is unknown.");
                    groups.push_back({label, {}, {}, {}});
                }
                auto& group = domain == spec.domains.end() ? groups.back() : groups[domain - spec.domains.begin()];
                group.box.add(box);
                group.items.push_back({std::move(shape), box, grow, h.layer == "F.Cu", h.layer == "B.Cu", {},
                                       label + " on " + h.layer, true});
            }
            if (required && !found) report.hardware_unknown.push_back("No hardware envelope for " + target + ".");
        };
        const auto marker = part.fields.find("ConductiveHardware");
        attach(0, {part.x_um, part.y_um}, marker != part.fields.end() && marker->second != "no", true);
        int hole = 0;
        const auto pads = node->find_all("pad");
        std::size_t index = 0;
        for (const auto& pad : part.pads) {
            while (index < pads.size() && pads[index]->size() < 4) ++index;
            if (is_mounting_hole_placement_pad(part, pad))
                attach(++hole, pad.position_um, true, index < pads.size() && has_placement(pads[index]));
            ++index;
        }
    }
    for (const auto& h : spec.hardware)
        if (!matched.contains(h.name))
            report.hardware_unknown.push_back("No part or hole for " + h.name + " (" + h.reference + ").");
}

}  // namespace

InsulationReport audit_insulation(const KiCadPcb& pcb, const InsulationSpec& spec) {
    const auto fab = default_fab_capability_profile(static_cast<int>(pcb.copper_layer_names().size()));
    return audit_insulation(pcb, spec, isolation_slot_limits(kDefaultMinInsideRadiusUm, fab, nullptr,
                                                            check_zone_fills(pcb).ok));
}

static InsulationReport audit_copper(const KiCadPcb& pcb, const InsulationSpec& spec,
                                     const IsolationSlotLimits* limits, const detail::RoutedDomains& extra) {
    InsulationReport report;
    report.construction = spec.construction;
    const std::size_t count = spec.domains.size();
    std::map<std::string, std::size_t> owner;
    std::vector<DomainFaults> faults(count);
    // KiCad 10 can name a net only on a drawing. Keep the board reader and
    // the router's net list unchanged.
    std::set<std::string> board_nets;
    for (const auto& net : pcb.nets)
        if (!net.name.empty()) board_nets.insert(net.name);
    const auto add_net = [&](const KiCadSExpr& item) {
        if (!supported_drawing(item) || !on_copper(item)) return;
        const auto* net = item.find("net");
        if (net && net->size() == 2 && net->items[1].quoted && !net->items[1].atom.empty())
            board_nets.insert(net->items[1].atom);
    };
    for (const auto& item : pcb.root.items) {
        add_net(item);
        if (item.head() == "footprint" || item.head() == "module")
            for (const auto& child : item.items) add_net(child);
    }
    std::vector<std::string> names;
    for (std::size_t d = 0; d < count; ++d) {
        const auto& domain = spec.domains[d];
        std::set<std::string> nets;
        for (const auto& pattern : domain.nets) {
            bool found = false;
            for (const auto& net : board_nets) {
                if (net != pattern && !glob_match(pattern, net, true)) continue;
                found = true;
                nets.insert(net);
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

    const auto has_z_rule = [](const InsulationRecord& r) {
        return r.min_interlayer_clearance_mm || r.max_dielectric_field_kv_per_mm;
    };
    const bool check_z = std::any_of(spec.pairs.begin(), spec.pairs.end(),
                                     [&](const auto& pair) { return has_z_rule(pair.record); });
    CopperMap copper(pcb, names, owner, check_z);
    // Include proposed copper before computing any distances. A third domain can
    // shorten a path even for a pair that the candidate does not belong to.
    for (std::size_t d = 0; d < extra.size(); ++d) {
        auto& group = copper.groups.at(d);
        for (const auto& item : extra[d]) {
            group.box.add(item.box);
            group.items.push_back(item);
            if (check_z) {
                auto& object = copper.interlayer[d].emplace_back();
                object.solids.push_back(item.shape);
                for (const auto& layer : pcb.copper_layer_names())
                    if (item.on_layer(layer)) object.layers.push_back(layer);
                object.barrel = object.layers.size() > 1;
            }
        }
    }
    const auto first_unknown = copper.groups.size();
    add_hardware(pcb, spec, report, copper.groups);
    const auto& groups = copper.groups;
    const auto surface_model = detail::build_board_surface_model(pcb);
    // Canonical order of inner copper layers for separate inner-layer distance reporting.
    std::vector<std::string> inner_layers;
    for (const auto& layer : pcb.copper_layer_names())
        if (layer != "F.Cu" && layer != "B.Cu") inner_layers.push_back(layer);
    for (const auto& group : groups)
        for (const auto& item : group.items)
            for (const auto& layer : item.inner_layers)
                if (std::find(inner_layers.begin(), inner_layers.end(), layer) == inner_layers.end())
                    inner_layers.push_back(layer);
    // A path between two domains can go through this copper. Thus it applies to every pair.
    std::vector<std::string> unmeasured;
    for (const auto& group : groups)
        unmeasured.insert(unmeasured.end(), group.unmeasured.begin(), group.unmeasured.end());

    auto effective_construction = [&](const InsulationRecord& r) -> const InsulationConstruction& {
        return r.construction.empty() ? spec.construction : r.construction;
    };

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
            if (row.records.size() > 1) {
                const auto& base_rec = row.records[0];
                const auto& base_con = effective_construction(base_rec);
                for (std::size_t k = 1; k < row.records.size(); ++k) {
                    const auto& rec = row.records[k];
                    const auto& con = effective_construction(rec);
                    if (rec.min_interlayer_clearance_mm != base_rec.min_interlayer_clearance_mm)
                        conflicts.insert("min_interlayer_clearance_mm");
                    if (rec.max_dielectric_field_kv_per_mm != base_rec.max_dielectric_field_kv_per_mm)
                        conflicts.insert("max_dielectric_field_kv_per_mm");
                    if (rec.min_inner_clearance_mm != base_rec.min_inner_clearance_mm)
                        conflicts.insert("min_inner_clearance_mm");
                    if (rec.reduced_clearance_mm != base_rec.reduced_clearance_mm)
                        conflicts.insert("reduced_clearance_mm");
                    if (rec.reduced_creepage_mm != base_rec.reduced_creepage_mm)
                        conflicts.insert("reduced_creepage_mm");
                    if (con.outer_surface != base_con.outer_surface) conflicts.insert("construction.outer_surface");
                    if (con.inner_layer != base_con.inner_layer) conflicts.insert("construction.inner_layer");
                    if (con.coating_type != base_con.coating_type) conflicts.insert("construction.coating_type");
                    if (con.qualifying_document != base_con.qualifying_document)
                        conflicts.insert("construction.qualifying_document");
                }
            }
            row.missing.assign(missing.begin(), missing.end());
            row.conflicts.assign(conflicts.begin(), conflicts.end());

            const bool construction_conflict =
                std::any_of(row.conflicts.begin(), row.conflicts.end(),
                            [](const std::string& name) { return name.starts_with("construction."); });
            if (row.records.empty()) row.construction = spec.construction;
            else if (!construction_conflict) row.construction = effective_construction(row.records[0]);

            std::vector<std::string> conflict_text, missing_text;
            if (!row.conflicts.empty())
                conflict_text.push_back("The records disagree on " + joined(row.conflicts) + ".");
            if (row.records.empty()) missing_text.push_back("No record for this pair.");
            if (!row.missing.empty()) missing_text.push_back("Missing: " + joined(row.missing) + ".");
            std::vector<std::string> unmeasured_text;
            for (const std::size_t d : {a, b}) {
                conflict_text.insert(conflict_text.end(), faults[d].conflicts.begin(), faults[d].conflicts.end());
                missing_text.insert(missing_text.end(), faults[d].missing.begin(), faults[d].missing.end());
                if (groups[d].items.empty()) unmeasured_text.push_back("Domain " + names[d] + " has no measured copper.");
            }
            if (!unmeasured.empty())
                unmeasured_text.push_back("The check cannot measure " + std::to_string(unmeasured.size()) +
                                          " copper object(s). The first is " + unmeasured.front() + ".");

            const auto air = detail::shortest_outer_air_gap(groups[a].items, groups[b].items);
            if (air.a) {
                row.air_distance_mm = to_mm(air.um);
                row.air_between = {air.a->label, air.b->label};
                row.air_path = {{air.point_a, air.layer}, {air.point_b, air.layer}};
            }
            for (const char* face : {"F.Cu", "B.Cu"}) {
                Gap face_gap;
                min_gap_on_layer(groups[a], groups[b], face, face_gap);
                if (face_gap.a)
                    row.outer_surface_distances.push_back(
                        {face, to_mm(face_gap.um), {face_gap.a->label, face_gap.b->label}});
            }
            for (const auto& layer : inner_layers) {
                Gap inner_gap;
                min_gap_on_layer(groups[a], groups[b], layer, inner_gap);
                if (!inner_gap.a) continue;
                const double mm = to_mm(inner_gap.um);
                row.inner_layer_distances.push_back({layer, mm, {inner_gap.a->label, inner_gap.b->label}});
                if (!row.inner_layer_distance_mm || mm < *row.inner_layer_distance_mm) {
                    row.inner_layer_distance_mm = mm;
                    row.inner_layer_name = layer;
                    row.inner_layer_between = {inner_gap.a->label, inner_gap.b->label};
                }
            }
            const auto bound = lower_bound(groups, a, b, false);
            if (bound.um < unlimited) row.lower_bound_mm = to_mm(bound.um);
            row.bound_through = bound.through;
            const double inner_gap_um = inner_direct_gap(groups[a], groups[b]);
            const auto inner_bound = lower_bound(groups, a, b, true);
            if (inner_bound.um < unlimited) row.inner_lower_bound_mm = to_mm(inner_bound.um);

            if (!row.records.empty() && conflict_text.empty()) {
                row.coating_credit = evaluate_coating_credit(row.construction,
                                                             row.records[0].reduced_clearance_mm.has_value(),
                                                             row.records[0].reduced_creepage_mm.has_value());
            }

            const bool complete = !row.records.empty() && row.missing.empty() && row.conflicts.empty();
            const auto between = row.a + " and " + row.b;
            std::optional<double> min_slot_um;
            if (complete) {
                for (const auto& record : row.records) {
                    if (record.min_slot_width_mm) {
                        min_slot_um = *record.min_slot_width_mm * 1000.0;
                        break;
                    }
                }
            }
            const auto surf = detail::shortest_surface_path(surface_model, groups[a].items, groups[b].items, min_slot_um);
            if (surf.covered && surf.distance_um) {
                row.surface_distance_mm = to_mm(*surf.distance_um);
                row.surface_between = surf.between;
                row.surface_path = surf.path;
            } else {
                row.surface_uncovered = surf.uncovered;
            }

            row.result = InsulationResult::Pass;
            for (const bool creepage : {false, true}) {
                InsulationCheck check;
                check.requirement = creepage ? "creepage" : "clearance";
                if (complete) {
                    const auto base = creepage ? row.records[0].min_creepage_mm : row.records[0].min_clearance_mm;
                    check.base_required_mm = base;
                    const bool apply_reduced =
                        creepage ? row.coating_credit.applied_creepage : row.coating_credit.applied_clearance;
                    if (apply_reduced) {
                        check.required_mm =
                            creepage ? row.records[0].reduced_creepage_mm : row.records[0].reduced_clearance_mm;
                        check.reduced_applied = true;
                        check.qualifying_document = row.coating_credit.qualifying_document;
                    } else {
                        check.required_mm = base;
                    }
                }
                check.measured_mm = creepage ? row.surface_distance_mm : row.air_distance_mm;
                auto unknown = [&](InsulationFindingKind kind, std::vector<std::string> reasons) {
                    check.finding = kind;
                    check.reasons = std::move(reasons);
                };
                if (!conflict_text.empty()) {
                    unknown(InsulationFindingKind::RecordConflict, conflict_text);
                } else if (!missing_text.empty()) {
                    unknown(InsulationFindingKind::InputMissing, missing_text);
                } else if (!creepage) {
                    if (row.air_distance_mm && *row.air_distance_mm < *check.required_mm) {
                        check.result = InsulationResult::Fail;
                        check.finding = InsulationFindingKind::ClearanceLow;
                        check.witness_path = row.air_path;
                        check.reasons = {"The air distance from " + row.air_between[0] + " to " + row.air_between[1] +
                                         " is " + net_bound_number(row.air_distance_mm) + " mm."};
                    } else if (!unmeasured_text.empty()) {
                        unknown(InsulationFindingKind::NotMeasured, unmeasured_text);
                    } else if (row.lower_bound_mm && *row.lower_bound_mm >= *check.required_mm) {
                        check.result = InsulationResult::Pass;
                    } else if (to_mm(bound.direct_um) >= *check.required_mm) {
                        unknown(InsulationFindingKind::NotMeasured,
                                {"Other copper is between " + between + ": " + joined(row.bound_through) +
                                 ". The path through it can be " + net_bound_number(row.lower_bound_mm) + " mm."});
                    } else {
                        unknown(InsulationFindingKind::NotMeasured,
                                {"Copper of " + between + " on different layers or on an inner layer is " +
                                 net_bound_number(to_mm(bound.direct_um)) +
                                 " mm apart in plan view. This check does not measure that path."});
                    }
                } else {
                    const bool separated = row.lower_bound_mm && *row.lower_bound_mm >= *check.required_mm;
                    if (surf.covered && row.surface_distance_mm && *row.surface_distance_mm < *check.required_mm) {
                        check.result = InsulationResult::Fail;
                        check.finding = InsulationFindingKind::CreepageLow;
                        check.measured_mm = row.surface_distance_mm;
                        check.witness_path = row.surface_path;
                        const std::string from = row.surface_between.size() >= 2 ? row.surface_between[0] : row.a;
                        const std::string to = row.surface_between.size() >= 2 ? row.surface_between[1] : row.b;
                        check.reasons = {"The surface distance from " + from + " to " + to + " is " +
                                         net_bound_number(row.surface_distance_mm) + " mm."};
                    } else if (!surf.covered && surf.distance_um && to_mm(*surf.distance_um) < *check.required_mm) {
                        check.result = InsulationResult::Fail;
                        check.finding = InsulationFindingKind::CreepageLow;
                        check.measured_mm = to_mm(*surf.distance_um);
                        check.witness_path = surf.path;
                        const std::string from = surf.between.size() >= 2 ? surf.between[0] : row.a;
                        const std::string to = surf.between.size() >= 2 ? surf.between[1] : row.b;
                        check.reasons = {"The surface distance from " + from + " to " + to + " is " +
                                         net_bound_number(check.measured_mm) + " mm."};
                    } else if (!unmeasured_text.empty()) {
                        unknown(InsulationFindingKind::NotMeasured, unmeasured_text);
                    } else if (!separated && bound.indirect_um < unlimited && to_mm(bound.indirect_um) < *check.required_mm) {
                        unknown(InsulationFindingKind::NotMeasured,
                                {"Other copper is between " + between + ": " + joined(bound.indirect_through) +
                                 ". The path through it can be " + net_bound_number(to_mm(bound.indirect_um)) + " mm."});
                    } else if (!separated && inner_gap_um < unlimited && to_mm(inner_gap_um) < *check.required_mm) {
                        unknown(InsulationFindingKind::NotMeasured,
                                {"Copper of " + between + " on an inner layer is " +
                                 net_bound_number(to_mm(inner_gap_um)) +
                                 " mm apart in plan view. This check does not measure inner-layer insulation."});
                    } else if (!separated && surf.needs_slot_width) {
                        unknown(InsulationFindingKind::InputMissing,
                                {"A slot, cutout, outer-edge notch or unplated hole lies between " + between +
                                 ", and min_slot_width_mm is not supplied."});
                    } else if (!separated && !surf.covered) {
                        unknown(InsulationFindingKind::NotMeasured,
                                surf.uncovered.empty()
                                    ? std::vector<std::string>{"The surface model does not cover this board geometry."}
                                    : surf.uncovered);
                    } else {
                        check.result = InsulationResult::Pass;
                    }
                }
                if (check.reduced_applied && !check.reasons.empty()) {
                    check.reasons.push_back("Reduced distance applied under qualifying document " +
                                            *check.qualifying_document + ".");
                }
                if (check.result == InsulationResult::Pass && !report.hardware_unknown.empty()) {
                    check.result = InsulationResult::Unknown;
                    unknown(InsulationFindingKind::InputMissing, report.hardware_unknown);
                }
                row.result = std::max(row.result, check.result);
                row.checks.push_back(std::move(check));
            }

            // Measure both sides. No record assigns a limit to an unknown potential.
            for (auto i = first_unknown; i < groups.size(); ++i) {
                for (const auto d : {a, b}) {
                    const auto& items = groups[i].items;
                    const auto gap = detail::shortest_outer_air_gap(items, groups[d].items);
                    const auto path = detail::shortest_surface_path(surface_model, items, groups[d].items, min_slot_um);
                    for (bool surface : {false, true}) {
                        auto& check = row.checks.emplace_back();
                        check.requirement = surface ? "creepage" : "clearance";
                        check.finding = InsulationFindingKind::InputMissing;
                        check.reasons = {"The potential of " + groups[i].name + " is unknown. The other domain is " +
                                         names[d] + "."};
                        if (!surface && gap.a) check.measured_mm = to_mm(gap.um);
                        if (surface && path.covered) check.measured_mm = to_mm(*path.distance_um);
                    }
                }
            }

            const bool any_inner_req =
                std::any_of(row.records.begin(), row.records.end(),
                            [](const InsulationRecord& r) { return r.min_inner_clearance_mm.has_value(); });
            if (any_inner_req) {
                InsulationCheck inner_check;
                inner_check.requirement = "inner_clearance";
                inner_check.measured_mm = row.inner_layer_distance_mm;
                if (complete && row.records[0].min_inner_clearance_mm) {
                    inner_check.base_required_mm = row.records[0].min_inner_clearance_mm;
                    inner_check.required_mm = row.records[0].min_inner_clearance_mm;
                }
                if (!conflict_text.empty()) {
                    inner_check.finding = InsulationFindingKind::RecordConflict;
                    inner_check.reasons = conflict_text;
                } else if (!missing_text.empty()) {
                    inner_check.finding = InsulationFindingKind::InputMissing;
                    inner_check.reasons = missing_text;
                } else if (row.inner_layer_distance_mm && *row.inner_layer_distance_mm < *inner_check.required_mm) {
                    inner_check.result = InsulationResult::Fail;
                    inner_check.finding = InsulationFindingKind::InnerClearanceLow;
                    inner_check.reasons = {"The inner-layer distance on " + row.inner_layer_name + " from " +
                                           row.inner_layer_between[0] + " to " + row.inner_layer_between[1] + " is " +
                                           net_bound_number(row.inner_layer_distance_mm) + " mm."};
                } else if (!unmeasured_text.empty()) {
                    inner_check.finding = InsulationFindingKind::NotMeasured;
                    inner_check.reasons = unmeasured_text;
                } else if (!has_inner_copper(groups[a]) || !has_inner_copper(groups[b]) ||
                           (row.inner_lower_bound_mm && *row.inner_lower_bound_mm >= *inner_check.required_mm)) {
                    inner_check.result = InsulationResult::Pass;
                } else if (to_mm(inner_bound.direct_um) >= *inner_check.required_mm) {
                    inner_check.finding = InsulationFindingKind::NotMeasured;
                    inner_check.reasons = {"Other inner-layer copper is between " + between + ": " +
                                           joined(inner_bound.through) + ". The inner-layer path through it can be " +
                                           net_bound_number(row.inner_lower_bound_mm) + " mm."};
                } else {
                    inner_check.finding = InsulationFindingKind::NotMeasured;
                    inner_check.reasons = {"Copper of " + between + " on different inner layers is " +
                                           net_bound_number(to_mm(inner_bound.direct_um)) +
                                           " mm apart in plan view. This check does not measure through-dielectric "
                                           "distance."};
                }
                row.result = std::max(row.result, inner_check.result);
                row.checks.push_back(std::move(inner_check));
            }

            if (std::any_of(row.records.begin(), row.records.end(), has_z_rule)) {
                if (!conflict_text.empty() || !missing_text.empty()) {
                    auto& check = row.checks.emplace_back();
                    check.requirement = "interlayer";
                    check.finding = conflict_text.empty() ? InsulationFindingKind::InputMissing
                                                          : InsulationFindingKind::RecordConflict;
                    check.reasons = conflict_text.empty() ? missing_text : conflict_text;
                    row.result = std::max(row.result, check.result);
                } else {
                    auto checks = detail::check_interlayer(pcb, row.records.front(), copper.interlayer[a],
                                                            copper.interlayer[b]);
                    for (auto& check : checks) {
                        if (check.result == InsulationResult::Pass && !unmeasured_text.empty()) {
                            check.result = InsulationResult::Unknown;
                            check.finding = InsulationFindingKind::NotMeasured;
                            check.reasons = unmeasured_text;
                        }
                        row.result = std::max(row.result, check.result);
                        row.checks.push_back(std::move(check));
                    }
                }
            }

            if (row.coating_credit.refused) {
                InsulationCheck credit_check;
                credit_check.requirement = "coating_credit";
                credit_check.result = InsulationResult::Unknown;
                credit_check.finding = InsulationFindingKind::UnqualifiedCoating;
                credit_check.reasons = row.coating_credit.refusal_reasons;
                row.result = std::max(row.result, credit_check.result);
                row.checks.push_back(std::move(credit_check));
            }
            if (limits)
                detail::propose_isolation_slots(row, *limits, pcb, surface_model, groups, a, b,
                                                min_slot_um, bound.indirect_um, inner_gap_um);
        }
    }
    return report;
}

InsulationReport audit_insulation(const KiCadPcb& pcb, const InsulationSpec& spec, const IsolationSlotLimits& limits) {
    return audit_copper(pcb, spec, &limits, {});
}

InsulationReport detail::audit_routed_insulation(const KiCadPcb& pcb, const InsulationSpec& spec,
                                                const RoutedDomains& extra) {
    // Candidate acceptance needs the verdict, never a proposed board modification.
    return audit_copper(pcb, spec, nullptr, extra);
}

}  // namespace kr
