// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_overlap.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "kr/audit_report.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/net_bounds.hpp"
#include "strict_json.hpp"

namespace kr {

const char* copper_overlap_role_name(CopperOverlapRole role) {
    switch (role) {
        case CopperOverlapRole::Switching: return "switching";
        case CopperOverlapRole::Quiet: return "quiet";
        case CopperOverlapRole::DrivenShield: return "driven_shield";
    }
    return "switching";
}

std::optional<CopperOverlapRole> parse_copper_overlap_role(std::string_view name) {
    if (name == "switching") return CopperOverlapRole::Switching;
    if (name == "quiet") return CopperOverlapRole::Quiet;
    if (name == "driven_shield") return CopperOverlapRole::DrivenShield;
    return std::nullopt;
}

const char* copper_overlap_status_name(CopperOverlapStatus status) {
    switch (status) {
        case CopperOverlapStatus::Pass: return "pass";
        case CopperOverlapStatus::Fail: return "fail";
        case CopperOverlapStatus::Unknown: return "unknown";
    }
    return "unknown";
}

const char* copper_overlap_finding_kind_name(CopperOverlapFindingKind kind) {
    switch (kind) {
        case CopperOverlapFindingKind::CapacitanceExceeded:
            return "copper-overlap.capacitance-exceeded";
        case CopperOverlapFindingKind::StackupMissing:
            return "copper-overlap.stackup-missing";
        case CopperOverlapFindingKind::NotMeasured:
            return "copper-overlap.not-measured";
    }
    return "copper-overlap.not-measured";
}

int CopperOverlapReport::count(CopperOverlapStatus status) const {
    return static_cast<int>(std::count_if(pairs.begin(), pairs.end(),
                                          [&](const auto& pair) { return pair.result == status; }));
}

std::set<std::string> copper_overlap_reference_exempt_nets(const CopperOverlapSpec& spec) {
    std::set<std::string> exempt;
    for (const auto& [net, role] : spec.nets) {
        if (role == CopperOverlapRole::Switching) exempt.insert(net);
    }
    for (const auto& pair : spec.pairs) {
        exempt.insert(pair.net_a);
        exempt.insert(pair.net_b);
    }
    return exempt;
}

namespace {

using Kind = detail::JsonValue::Kind;

[[noreturn]] void reject(const std::string& message) { throw std::invalid_argument(message); }

std::string read_net_text(const detail::JsonValue& value, const std::string& where) {
    if (value.kind != Kind::String || !detail::valid_name(value.str_val))
        reject("Specify a non-empty net name for " + where + ".");
    return value.str_val;
}

std::string fmt_num(double value, int decimals = 6) {
    if (!std::isfinite(value)) return "0";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(decimals) << value;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

std::string json_str(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    for (const char ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            out += '\\';
            out += ch;
        } else if (u < 0x20) {
            out += "\\u00";
            out += kHex[(u >> 4) & 0xF];
            out += kHex[u & 0xF];
        } else {
            out += ch;
        }
    }
    out += '"';
    return out;
}

std::string html_esc(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c; break;
        }
    }
    return out;
}

bool boxes_intersect(const Box& a, const Box& b) {
    return !a.empty() && !b.empty() && a.x1 >= b.x0 - 1e-6 && b.x1 >= a.x0 - 1e-6 &&
           a.y1 >= b.y0 - 1e-6 && b.y1 >= a.y0 - 1e-6;
}

bool box_intersection(const Box& a, const Box& b, Box& out) {
    if (!boxes_intersect(a, b)) return false;
    out.x0 = std::max(a.x0, b.x0);
    out.y0 = std::max(a.y0, b.y0);
    out.x1 = std::min(a.x1, b.x1);
    out.y1 = std::min(a.y1, b.y1);
    return !out.empty();
}

bool finite_shape(const Shape& shape) {
    double sum = shape.a.x + shape.a.y + shape.b.x + shape.b.y + shape.r;
    for (const auto& p : shape.pts) sum += p.x + p.y;
    return std::isfinite(sum);
}

const KiCadSExpr* board_record(const KiCadPcb& pcb, std::size_t index) {
    return index > 0 && index < pcb.root.size() ? &pcb.root.items[index] : nullptr;
}

bool has_number(const KiCadSExpr* field, std::size_t index) {
    if (!field || field->size() <= index || field->items[index].is_list) return false;
    const auto& text = field->items[index].atom;
    double value = 0.0;
    const auto [end, error] = kr::from_chars_double(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() && std::isfinite(value);
}

bool has_point(const KiCadSExpr* record, const char* key) {
    return !record || (has_number(record->find(key), 1) && has_number(record->find(key), 2));
}

bool has_placement(const KiCadSExpr* record) {
    return has_point(record, "at") &&
           (!record || record->find("at")->size() < 4 || has_number(record->find("at"), 3));
}

struct PadHoleInfo {
    Vec2 size_um;
    bool oval = false;
};

std::optional<PadHoleInfo> pad_hole_info(const KiCadPad& pad, const KiCadSExpr* node) {
    PadHoleInfo hole{{pad.drill_um, pad.drill_um}, false};
    if (const auto* drill = node ? node->find("drill") : nullptr) {
        hole.oval = drill->size() >= 2 && drill->atom_at(1) == "oval";
        const std::size_t x = hole.oval ? 2 : 1;
        if (!has_number(drill, x)) return std::nullopt;
        hole.size_um.x = hole.size_um.y = drill->number_at(x) * 1000.0;
        if (drill->size() > x + 1 && !drill->items[x + 1].is_list) {
            if (!hole.oval || !has_number(drill, x + 1)) return std::nullopt;
            hole.size_um.y = drill->number_at(x + 1) * 1000.0;
        }
    }
    if (!(hole.size_um.x > 0.0) || !(hole.size_um.y > 0.0)) return std::nullopt;
    return hole;
}

bool is_bare_npth(const KiCadPad& pad, const std::optional<PadHoleInfo>& hole) {
    return pad.pad_type == "np_thru_hole" && hole &&
           pad.pad_shape == (hole->oval ? "oval" : "circle") &&
           pad.drill_offset_um.x == 0.0 && pad.drill_offset_um.y == 0.0 &&
           hole->size_um.x >= pad.size_um.x && hole->size_um.y >= pad.size_um.y;
}

std::vector<Shape> extract_pad_copper_shapes(const KiCadPad& pad, const KiCadSExpr* node) {
    if (pad.pad_shape != "custom") return detail::exact_pad_shapes(pad, node);
    const auto* primitives = node ? node->find("primitives") : nullptr;
    if (!primitives || pad.drill_offset_um.x != 0.0 || pad.drill_offset_um.y != 0.0) return {};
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
            const auto* center = item.find("center");
            const auto* end = item.find("end");
            if (center->number_at(1) == end->number_at(1) && center->number_at(2) == end->number_at(2)) return {};
        } else {
            const auto* points = item.head() == "gr_poly" ? item.find("pts") : nullptr;
            if (!points || points->size() < 4) return {};
            for (std::size_t k = 1; k < points->size(); ++k)
                if (points->items[k].head() != "xy" || points->items[k].size() < 3) return {};
        }
        const auto* stroke = item.find("stroke");
        const auto* width = stroke ? stroke->find("width") : item.find("width");
        if (!has_number(width, 1) || width->number_at(1) < 0.0 ||
            (item.head() == "gr_line" && width->number_at(1) == 0.0))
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

bool complete_zone_fill(const KiCadSExpr& zone) {
    if (zone.find("fill_segments")) return false;
    for (const auto* fill : zone.find_all("filled_polygon")) {
        const auto* points = fill->find("pts");
        if (!points || points->size() < 4) return false;
        for (std::size_t i = 1; i < points->size(); ++i)
            if (points->items[i].head() != "xy" || points->items[i].size() < 3) return false;
    }
    return true;
}

struct TaggedShape {
    Shape shape;
    Box box;
    std::string net;
};

struct LayerNetCopper {
    std::vector<TaggedShape> solids;
    std::vector<TaggedShape> holes;
    Box bbox;

    void add_solid(Shape s, const std::string& net) {
        const Box b = s.bbox();
        if (!finite_shape(s) || b.empty()) return;
        bbox.add(b);
        solids.push_back({std::move(s), b, net});
    }

    void add_hole(Shape s, const std::string& net) {
        const Box b = s.bbox();
        if (!finite_shape(s) || b.empty()) return;
        holes.push_back({std::move(s), b, net});
    }
};

struct BoardCopperIndex {
    // Ordered top-to-bottom copper layer names and their 0-based order.
    std::vector<std::string> copper_layers;
    std::map<std::string, int> layer_order;
    // Per-(net, layer) copper geometry.
    std::map<std::string, std::map<std::string, LayerNetCopper>> by_net_layer;
    // Per-layer union of all copper shapes across all nets (for intermediate-layer shielding).
    std::map<std::string, std::vector<TaggedShape>> all_by_layer;
    // Unmeasured copper notes per net.
    std::map<std::string, std::vector<std::string>> unmeasured_by_net;

    explicit BoardCopperIndex(const KiCadPcb& pcb) {
        // Use stackup copper order when present; fall back to board copper layer order.
        if (pcb.stackup.has_stackup && !pcb.stackup.copper_layers.empty()) {
            for (const auto& cl : pcb.stackup.copper_layers) {
                if (!cl.canonical_name.empty() && !layer_order.contains(cl.canonical_name)) {
                    layer_order[cl.canonical_name] = static_cast<int>(copper_layers.size());
                    copper_layers.push_back(cl.canonical_name);
                }
            }
        }
        for (const auto& name : pcb.copper_layer_names()) {
            if (!layer_order.contains(name)) {
                layer_order[name] = static_cast<int>(copper_layers.size());
                copper_layers.push_back(name);
            }
        }

        const auto add_solid_on_layer = [&](const std::string& net, const std::string& layer, const Shape& sh) {
            if (net.empty() || !layer_order.contains(layer)) return;
            const Box b = sh.bbox();
            if (!finite_shape(sh) || b.empty()) return;
            by_net_layer[net][layer].add_solid(sh, net);
            all_by_layer[layer].push_back({sh, b, net});
        };

        const auto add_hole_on_layer = [&](const std::string& net, const std::string& layer, const Shape& sh) {
            if (net.empty() || !layer_order.contains(layer)) return;
            by_net_layer[net][layer].add_hole(sh, net);
        };

        const auto note_unmeasured = [&](const std::string& net, const std::string& reason) {
            if (!net.empty()) unmeasured_by_net[net].push_back(reason);
        };

        // 1. Tracks (segments).
        for (const auto& s : pcb.segments) {
            const auto* node = board_record(pcb, s.top_level_index);
            if (!(s.width_um > 0.0) || !has_point(node, "start") || !has_point(node, "end") ||
                !std::isfinite(s.start_um.x) || !std::isfinite(s.start_um.y) ||
                !std::isfinite(s.end_um.x) || !std::isfinite(s.end_um.y)) {
                note_unmeasured(s.net_name, "Invalid track geometry on " + s.layer + ".");
                continue;
            }
            add_solid_on_layer(s.net_name, s.layer, Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5));
        }

        // 2. Routed arcs.
        for (const auto& arc : pcb.arcs) {
            const Vec2 first = arc.mid_um - arc.start_um;
            const Vec2 second = arc.end_um - arc.mid_um;
            const double turn = cross(first, second);
            if (!(arc.width_um > 0.0) || !std::isfinite(turn) || (turn == 0.0 && dot(first, second) < 0.0)) {
                note_unmeasured(arc.net_name, "Invalid arc geometry on " + arc.layer + ".");
                continue;
            }
            for (const auto& chord : arc.chords(false)) {
                add_solid_on_layer(arc.net_name, arc.layer,
                                   Shape::capsule(chord.start_um, chord.end_um, chord.width_um * 0.5));
            }
        }

        // 3. Vias.
        for (const auto& v : pcb.vias) {
            if (!(v.size_um > 0.0) || v.span_layers.empty() || !v.padstack_raw.empty() ||
                !has_point(board_record(pcb, v.top_level_index), "at") ||
                !std::isfinite(v.position_um.x) || !std::isfinite(v.position_um.y)) {
                note_unmeasured(v.net_name, "Unsupported or invalid via geometry.");
                continue;
            }
            const Shape land = Shape::circle(v.position_um, v.size_um * 0.5);
            const bool has_drill = (v.drill_um > 0.0 && std::isfinite(v.drill_um));
            for (const auto& layer : v.span_layers) {
                add_solid_on_layer(v.net_name, layer, land);
                if (has_drill) add_hole_on_layer(v.net_name, layer, Shape::circle(v.position_um, v.drill_um * 0.5));
            }
        }

        // 4. Footprint pads.
        for (const auto& fp : pcb.footprints) {
            const auto* node = board_record(pcb, fp.top_level_index);
            const bool placed = has_placement(node);
            std::vector<const KiCadSExpr*> pad_nodes;
            if (node) {
                for (const auto* pn : node->find_all("pad")) {
                    if (pn->size() >= 4) pad_nodes.push_back(pn);
                }
            }
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& pad = fp.pads[i];
                const auto* pn = i < pad_nodes.size() ? pad_nodes[i] : nullptr;
                const std::string label = "pad " + fp.reference + "-" + pad.pad_number;
                const bool plated = (pad.pad_type == "thru_hole");
                const bool drilled = plated || (pad.pad_type == "np_thru_hole");
                if (pad.copper_layers.empty()) {
                    if (plated) note_unmeasured(pad.net_name, "Through-hole " + label + " has no copper layers.");
                    continue;
                }
                const auto hole = pad_hole_info(pad, pn);
                if (!placed || !has_placement(pn) || (plated && !hole)) {
                    note_unmeasured(pad.net_name, "Invalid placement or drill on " + label + ".");
                    continue;
                }
                if (is_bare_npth(pad, hole)) continue;
                const auto shapes = extract_pad_copper_shapes(pad, pn);
                if (shapes.empty()) {
                    note_unmeasured(pad.net_name, "Unsupported shape on " + label + ".");
                    continue;
                }
                std::optional<Shape> drill_shape;
                if (drilled && hole) {
                    if (hole->oval && hole->size_um.x != hole->size_um.y) {
                        KiCadPad hpad = pad;
                        hpad.pad_shape = "oval";
                        hpad.size_um = hole->size_um;
                        hpad.drill_offset_um = {};
                        drill_shape = hpad.copper_shape_world();
                    } else {
                        drill_shape = Shape::circle(pad.position_um, hole->size_um.x * 0.5);
                    }
                }
                for (const auto& layer : pad.copper_layers) {
                    for (const auto& sh : shapes) add_solid_on_layer(pad.net_name, layer, sh);
                    if (drill_shape) add_hole_on_layer(pad.net_name, layer, *drill_shape);
                }
            }
        }

        // 5. Copper zones (filled polygons).
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout) continue;
            const auto* node = board_record(pcb, zone.top_level_index);
            const std::string zlabel = "zone " + (zone.name.empty() ? zone.net_name : zone.name);
            std::vector<std::string> zlayers;
            for (const auto& l : zone.layers) {
                if (l.ends_with(".Cu")) zlayers.push_back(l);
            }
            if (zlayers.empty()) continue;
            for (const auto& l : zlayers) {
                const bool has_fill = std::any_of(zone.filled_polygons.begin(), zone.filled_polygons.end(),
                                                  [&](const auto& fp) { return fp.layer == l; });
                if (!has_fill) {
                    note_unmeasured(zone.net_name, zlabel + " has no fill on " + l + ".");
                }
            }
            if (node && !complete_zone_fill(*node)) {
                note_unmeasured(zone.net_name, zlabel + " has an incomplete fill.");
            }
            for (const auto& fill : zone.filled_polygons) {
                if (fill.pts_um.size() < 3) continue;
                add_solid_on_layer(zone.net_name, fill.layer, Shape::polygon(fill.pts_um));
            }
        }
    }
};

struct StackupDielectricInfo {
    bool valid = false;
    double total_thickness_um = 0.0;
    double sum_d_over_er_um = 0.0;
    double effective_er = 0.0;
    std::string reason;
};

StackupDielectricInfo query_stackup_between(const KiCadPcb& pcb,
                                            const std::string& layer_a,
                                            const std::string& layer_b) {
    StackupDielectricInfo out;
    if (!pcb.stackup.has_stackup) {
        out.reason = "Board stackup is missing; cannot estimate parallel-plate capacitance between " +
                     layer_a + " and " + layer_b + ".";
        return out;
    }
    const auto* ca = pcb.stackup.find_copper(layer_a);
    const auto* cb = pcb.stackup.find_copper(layer_b);
    if (!ca || !cb || ca->stackup_index < 0 || cb->stackup_index < 0) {
        out.reason = "Stackup lacks copper layer entry for '" + (!ca ? layer_a : layer_b) + "'.";
        return out;
    }
    if (ca->stackup_index == cb->stackup_index) {
        out.reason = "Layers '" + layer_a + "' and '" + layer_b + "' share one stackup index.";
        return out;
    }

    // Verify every consecutive copper pair between layer_a and layer_b has at least one dielectric ply.
    std::size_t idx_a = pcb.stackup.copper_layers.size();
    std::size_t idx_b = pcb.stackup.copper_layers.size();
    for (std::size_t i = 0; i < pcb.stackup.copper_layers.size(); ++i) {
        if (pcb.stackup.copper_layers[i].canonical_name == layer_a) idx_a = i;
        if (pcb.stackup.copper_layers[i].canonical_name == layer_b) idx_b = i;
    }
    if (idx_a == pcb.stackup.copper_layers.size() || idx_b == pcb.stackup.copper_layers.size()) {
        out.reason = "Stackup copper ordering is incomplete for " + layer_a + " and " + layer_b + ".";
        return out;
    }
    const std::size_t lo_cu = std::min(idx_a, idx_b);
    const std::size_t hi_cu = std::max(idx_a, idx_b);
    for (std::size_t i = lo_cu; i < hi_cu; ++i) {
        const auto& c0 = pcb.stackup.copper_layers[i].canonical_name;
        const auto& c1 = pcb.stackup.copper_layers[i + 1].canonical_name;
        if (pcb.stackup.dielectrics_between(c0, c1).empty()) {
            out.reason = "Stackup lacks a dielectric layer between " + c0 + " and " + c1 + ".";
            return out;
        }
    }

    const auto plies = pcb.stackup.dielectrics_between(layer_a, layer_b);
    if (plies.empty()) {
        out.reason = "Stackup lacks a dielectric layer between " + layer_a + " and " + layer_b + ".";
        return out;
    }

    double sum_d_um = 0.0;
    double sum_d_over_er = 0.0;
    for (const auto* ply : plies) {
        std::string label = ply->name.empty() ? "dielectric" : ply->name;
        if (ply->sublayer_index > 0) label += " (sublayer " + std::to_string(ply->sublayer_index) + ")";
        if (!ply->thickness_um || !std::isfinite(*ply->thickness_um) || *ply->thickness_um <= 0.0) {
            out.reason = "Stackup dielectric '" + label + "' between " + layer_a + " and " + layer_b +
                         " is missing a positive thickness.";
            return out;
        }
        if (!ply->epsilon_r || !std::isfinite(*ply->epsilon_r) || *ply->epsilon_r < 1.0) {
            out.reason = "Stackup dielectric '" + label + "' between " + layer_a + " and " + layer_b +
                         " is missing epsilon_r (>= 1.0).";
            return out;
        }
        sum_d_um += *ply->thickness_um;
        sum_d_over_er += (*ply->thickness_um) / (*ply->epsilon_r);
    }
    if (!(sum_d_um > 0.0) || !(sum_d_over_er > 0.0)) {
        out.reason = "Invalid total dielectric thickness between " + layer_a + " and " + layer_b + ".";
        return out;
    }
    out.valid = true;
    out.total_thickness_um = sum_d_um;
    out.sum_d_over_er_um = sum_d_over_er;
    out.effective_er = sum_d_um / sum_d_over_er;
    return out;
}

// Compute Area((A \cap B) \setminus E) in um^2 using exact solid_union_area inclusion-exclusion:
//   Area((A \cap B) \setminus E) = Area(A \cup E) + Area(B \cup E) - Area(A \cup B \cup E) - Area(E)
// Pre-filters shapes by bounding-box overlap to avoid touching distant copper.
double compute_overlap_um2(const std::vector<Shape>& a_shapes,
                           const std::vector<Shape>& b_shapes,
                           const std::vector<Shape>& exclude_shapes) {
    if (a_shapes.empty() || b_shapes.empty()) return 0.0;
    std::vector<Shape> a_filt;
    std::vector<Shape> b_filt;
    a_filt.reserve(a_shapes.size());
    b_filt.reserve(b_shapes.size());

    std::vector<Box> a_boxes(a_shapes.size());
    std::vector<Box> b_boxes(b_shapes.size());
    for (std::size_t i = 0; i < a_shapes.size(); ++i) a_boxes[i] = a_shapes[i].bbox();
    for (std::size_t j = 0; j < b_shapes.size(); ++j) b_boxes[j] = b_shapes[j].bbox();

    std::vector<bool> a_keep(a_shapes.size(), false);
    std::vector<bool> b_keep(b_shapes.size(), false);
    Box overlap_region;
    for (std::size_t i = 0; i < a_shapes.size(); ++i) {
        for (std::size_t j = 0; j < b_shapes.size(); ++j) {
            Box inter;
            if (box_intersection(a_boxes[i], b_boxes[j], inter)) {
                a_keep[i] = true;
                b_keep[j] = true;
                overlap_region.add(inter);
            }
        }
    }
    if (overlap_region.empty()) return 0.0;
    for (std::size_t i = 0; i < a_shapes.size(); ++i)
        if (a_keep[i]) a_filt.push_back(a_shapes[i]);
    for (std::size_t j = 0; j < b_shapes.size(); ++j)
        if (b_keep[j]) b_filt.push_back(b_shapes[j]);
    if (a_filt.empty() || b_filt.empty()) return 0.0;

    std::vector<Shape> e_filt;
    for (const auto& e : exclude_shapes) {
        if (boxes_intersect(e.bbox(), overlap_region)) e_filt.push_back(e);
    }

    double area_um2 = 0.0;
    if (e_filt.empty()) {
        std::vector<Shape> ab;
        ab.reserve(a_filt.size() + b_filt.size());
        ab.insert(ab.end(), a_filt.begin(), a_filt.end());
        ab.insert(ab.end(), b_filt.begin(), b_filt.end());
        area_um2 = solid_union_area(a_filt) + solid_union_area(b_filt) - solid_union_area(ab);
    } else {
        std::vector<Shape> ae;
        ae.reserve(a_filt.size() + e_filt.size());
        ae.insert(ae.end(), a_filt.begin(), a_filt.end());
        ae.insert(ae.end(), e_filt.begin(), e_filt.end());

        std::vector<Shape> be;
        be.reserve(b_filt.size() + e_filt.size());
        be.insert(be.end(), b_filt.begin(), b_filt.end());
        be.insert(be.end(), e_filt.begin(), e_filt.end());

        std::vector<Shape> abe;
        abe.reserve(a_filt.size() + b_filt.size() + e_filt.size());
        abe.insert(abe.end(), a_filt.begin(), a_filt.end());
        abe.insert(abe.end(), b_filt.begin(), b_filt.end());
        abe.insert(abe.end(), e_filt.begin(), e_filt.end());

        area_um2 = solid_union_area(ae) + solid_union_area(be) - solid_union_area(abe) - solid_union_area(e_filt);
    }
    if (!std::isfinite(area_um2) || area_um2 < 1e-4) return 0.0;
    return area_um2;
}

std::optional<Vec2> overlap_bbox_center(const LayerNetCopper& a, const LayerNetCopper& b) {
    Box combined;
    for (const auto& sa : a.solids) {
        for (const auto& sb : b.solids) {
            Box inter;
            if (box_intersection(sa.box, sb.box, inter)) combined.add(inter);
        }
    }
    if (combined.empty()) return std::nullopt;
    return Vec2{(combined.x0 + combined.x1) * 0.5, (combined.y0 + combined.y1) * 0.5};
}

}  // namespace

CopperOverlapSpec parse_copper_overlap_json(std::string_view text) {
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) reject(error);
    if (root.kind != Kind::Object) reject("Expected a JSON object for copper overlap specification.");
    const auto& fields = root.obj_val;
    if (!fields.contains("schema_version") || fields.at("schema_version").kind != Kind::Number ||
        fields.at("schema_version").num_val != 1)
        reject("Specify schema_version 1.");
    for (const auto& [key, value] : fields) {
        (void)value;
        if (key != "schema_version" && key != "nets" && key != "pairs")
            reject("Unknown top-level key '" + key + "'.");
    }

    CopperOverlapSpec spec;
    if (const auto it = fields.find("nets"); it != fields.end()) {
        if (it->second.kind != Kind::Object) reject("Specify a JSON object for 'nets'.");
        for (const auto& [net, role_val] : it->second.obj_val) {
            if (!detail::valid_name(net)) reject("Invalid net name in 'nets'.");
            if (role_val.kind != Kind::String)
                reject("Specify a role string ('switching', 'quiet', or 'driven_shield') for net '" + net + "'.");
            const auto role = parse_copper_overlap_role(role_val.str_val);
            if (!role)
                reject("Unknown role '" + role_val.str_val + "' for net '" + net +
                       "'; expected 'switching', 'quiet', or 'driven_shield'.");
            spec.nets[net] = *role;
        }
    }

    if (const auto it = fields.find("pairs"); it != fields.end()) {
        if (it->second.kind != Kind::Array) reject("Specify a JSON array for 'pairs'.");
        std::set<std::pair<std::string, std::string>> seen_pairs;
        for (std::size_t i = 0; i < it->second.arr_val.size(); ++i) {
            const auto& entry = it->second.arr_val[i];
            const std::string where = "pairs[" + std::to_string(i) + "]";
            if (entry.kind != Kind::Object) reject("Expected an object for " + where + ".");
            for (const auto& [key, val] : entry.obj_val) {
                (void)val;
                if (key != "between" && key != "max_capacitance_pf")
                    reject("Unknown key '" + key + "' in " + where + ".");
            }
            const auto between = entry.obj_val.find("between");
            if (between == entry.obj_val.end() || between->second.kind != Kind::Array ||
                between->second.arr_val.size() != 2)
                reject("Specify two net names in 'between' for " + where + ".");
            const auto limit = entry.obj_val.find("max_capacitance_pf");
            if (limit == entry.obj_val.end() || limit->second.kind != Kind::Number ||
                !std::isfinite(limit->second.num_val) || limit->second.num_val <= 0.0)
                reject("Specify a positive number for 'max_capacitance_pf' in " + where + ".");

            CopperOverlapPairSpec pair;
            pair.net_a = read_net_text(between->second.arr_val[0], where + ".between[0]");
            pair.net_b = read_net_text(between->second.arr_val[1], where + ".between[1]");
            if (pair.net_a == pair.net_b)
                reject("A pair needs two different nets, not '" + pair.net_a + "' twice.");
            if (pair.net_b < pair.net_a) std::swap(pair.net_a, pair.net_b);
            if (!seen_pairs.emplace(pair.net_a, pair.net_b).second)
                reject("Duplicate capacitance limit for net pair '" + pair.net_a + "' / '" + pair.net_b + "'.");
            pair.max_capacitance_pf = limit->second.num_val;
            spec.pairs.push_back(std::move(pair));
        }
    }

    if (spec.empty()) reject("Specify at least one marked net or capacitance limit pair.");
    return spec;
}

CopperOverlapReport audit_copper_overlap(const KiCadPcb& pcb, const CopperOverlapSpec& spec) {
    CopperOverlapReport report;
    report.nets = spec.nets;
    if (spec.pairs.empty()) return report;

    const BoardCopperIndex index(pcb);

    // Sort pairs deterministically by (net_a, net_b).
    std::vector<CopperOverlapPairSpec> ordered_pairs = spec.pairs;
    for (auto& p : ordered_pairs) {
        if (p.net_b < p.net_a) std::swap(p.net_a, p.net_b);
    }
    std::sort(ordered_pairs.begin(), ordered_pairs.end(), [](const auto& x, const auto& y) {
        return std::tie(x.net_a, x.net_b) < std::tie(y.net_a, y.net_b);
    });

    for (const auto& pair_spec : ordered_pairs) {
        CopperOverlapPairResult row;
        row.net_a = pair_spec.net_a;
        row.net_b = pair_spec.net_b;
        row.max_capacitance_pf = pair_spec.max_capacitance_pf;
        if (const auto it = spec.nets.find(row.net_a); it != spec.nets.end()) row.role_a = it->second;
        if (const auto it = spec.nets.find(row.net_b); it != spec.nets.end()) row.role_b = it->second;

        std::vector<std::string> unmeasured_reasons;
        if (!pcb.find_net(row.net_a))
            unmeasured_reasons.push_back("Net '" + row.net_a + "' is not present on the board.");
        if (!pcb.find_net(row.net_b))
            unmeasured_reasons.push_back("Net '" + row.net_b + "' is not present on the board.");
        for (const auto& net : {row.net_a, row.net_b}) {
            if (const auto it = index.unmeasured_by_net.find(net); it != index.unmeasured_by_net.end()) {
                for (const auto& msg : it->second) unmeasured_reasons.push_back("Net '" + net + "': " + msg);
            }
        }

        const auto it_a = index.by_net_layer.find(row.net_a);
        const auto it_b = index.by_net_layer.find(row.net_b);

        double total_unshielded_mm2 = 0.0;
        double total_shielded_mm2 = 0.0;
        double measured_c_pf = 0.0;
        double worst_layer_area_mm2 = -1.0;
        std::vector<std::string> stackup_reasons;

        if (it_a != index.by_net_layer.end() && it_b != index.by_net_layer.end()) {
            // Iterate layer pairs in deterministic stackup order.
            for (const auto& la : index.copper_layers) {
                const auto la_it = it_a->second.find(la);
                if (la_it == it_a->second.end() || la_it->second.solids.empty()) continue;
                const int ord_a = index.layer_order.at(la);
                for (const auto& lb : index.copper_layers) {
                    if (la == lb) continue;
                    const auto lb_it = it_b->second.find(lb);
                    if (lb_it == it_b->second.end() || lb_it->second.solids.empty()) continue;
                    if (!boxes_intersect(la_it->second.bbox, lb_it->second.bbox)) continue;

                    std::vector<Shape> a_solids;
                    a_solids.reserve(la_it->second.solids.size());
                    for (const auto& ts : la_it->second.solids) a_solids.push_back(ts.shape);
                    std::vector<Shape> b_solids;
                    b_solids.reserve(lb_it->second.solids.size());
                    for (const auto& ts : lb_it->second.solids) b_solids.push_back(ts.shape);

                    std::vector<Shape> holes;
                    holes.reserve(la_it->second.holes.size() + lb_it->second.holes.size());
                    for (const auto& h : la_it->second.holes) holes.push_back(h.shape);
                    for (const auto& h : lb_it->second.holes) holes.push_back(h.shape);

                    const double raw_um2 = compute_overlap_um2(a_solids, b_solids, holes);
                    if (raw_um2 <= 0.0) continue;

                    // Collect copper on strictly intermediate layers between la and lb.
                    const int ord_b = index.layer_order.at(lb);
                    const int lo_ord = std::min(ord_a, ord_b);
                    const int hi_ord = std::max(ord_a, ord_b);
                    std::vector<Shape> exclude = holes;
                    std::vector<const TaggedShape*> mid_candidates;
                    Box pair_overlap_box;
                    box_intersection(la_it->second.bbox, lb_it->second.bbox, pair_overlap_box);

                    for (int m = lo_ord + 1; m < hi_ord; ++m) {
                        const auto& mid_layer = index.copper_layers[static_cast<std::size_t>(m)];
                        const auto mit = index.all_by_layer.find(mid_layer);
                        if (mit == index.all_by_layer.end()) continue;
                        for (const auto& ts : mit->second) {
                            if (ts.net.empty()) continue;
                            if (boxes_intersect(ts.box, pair_overlap_box)) {
                                exclude.push_back(ts.shape);
                                mid_candidates.push_back(&ts);
                            }
                        }
                    }

                    const double unshielded_um2 =
                        mid_candidates.empty() ? raw_um2 : compute_overlap_um2(a_solids, b_solids, exclude);
                    const double shielded_um2 = std::max(0.0, raw_um2 - unshielded_um2);

                    CopperOverlapLayerPair lp;
                    lp.layer_a = la;
                    lp.layer_b = lb;
                    lp.overlap_area_mm2 = unshielded_um2 / 1e6;
                    lp.shielded_area_mm2 = shielded_um2 / 1e6;
                    lp.center_um = overlap_bbox_center(la_it->second, lb_it->second);

                    if (shielded_um2 > 0.0) {
                        std::set<std::string> shield_net_set;
                        for (const auto* ts : mid_candidates) {
                            if (ts->net.empty() || shield_net_set.contains(ts->net)) continue;
                            std::vector<Shape> single_mid = holes;
                            single_mid.push_back(ts->shape);
                            if (compute_overlap_um2(a_solids, b_solids, single_mid) < raw_um2 - 1e-4) {
                                shield_net_set.insert(ts->net);
                            }
                        }
                        lp.shield_nets.assign(shield_net_set.begin(), shield_net_set.end());
                    }

                    if (unshielded_um2 > 0.0) {
                        const StackupDielectricInfo stack = query_stackup_between(pcb, la, lb);
                        if (stack.valid) {
                            lp.dielectric_thickness_mm = stack.total_thickness_um / 1000.0;
                            lp.effective_epsilon_r = stack.effective_er;
                            const double c_pf =
                                kVacuumPermittivityPfPerMm * lp.overlap_area_mm2 / (stack.sum_d_over_er_um / 1000.0);
                            lp.estimated_capacitance_pf = c_pf;
                            measured_c_pf += c_pf;
                        } else {
                            stackup_reasons.push_back(stack.reason);
                        }
                    } else {
                        lp.estimated_capacitance_pf = 0.0;
                    }

                    total_unshielded_mm2 += lp.overlap_area_mm2;
                    total_shielded_mm2 += lp.shielded_area_mm2;
                    if (lp.overlap_area_mm2 > worst_layer_area_mm2 && lp.center_um) {
                        worst_layer_area_mm2 = lp.overlap_area_mm2;
                        row.overlap_center_um = lp.center_um;
                    }
                    row.layer_pairs.push_back(std::move(lp));
                }
            }
        }

        row.overlap_area_mm2 = total_unshielded_mm2;
        row.shielded_area_mm2 = total_shielded_mm2;

        // Classify pair status:
        // 1. If already-measured overlap capacitance exceeds the limit, report Fail immediately.
        // 2. Otherwise if stackup data is missing on any overlapping layer pair, report Unknown (StackupMissing).
        // 3. Otherwise if any copper on either net is unmeasured (or net is absent), report Unknown (NotMeasured).
        // 4. Otherwise report Pass with the parallel-plate capacitance estimate.
        if (measured_c_pf > row.max_capacitance_pf) {
            row.result = CopperOverlapStatus::Fail;
            row.finding = CopperOverlapFindingKind::CapacitanceExceeded;
            row.estimated_capacitance_pf = measured_c_pf;
            row.reasons.push_back(
                "Parallel-plate capacitance estimate of " + fmt_num(measured_c_pf, 4) +
                " pF exceeds the limit of " + fmt_num(row.max_capacitance_pf, 4) + " pF across " +
                fmt_num(total_unshielded_mm2, 4) + " mm^2 of overlapping copper.");
            for (const auto& r : stackup_reasons) row.reasons.push_back(r);
            for (const auto& r : unmeasured_reasons) row.reasons.push_back(r);
        } else if (!stackup_reasons.empty()) {
            row.result = CopperOverlapStatus::Unknown;
            row.finding = CopperOverlapFindingKind::StackupMissing;
            row.estimated_capacitance_pf = std::nullopt;
            row.reasons = std::move(stackup_reasons);
            for (const auto& r : unmeasured_reasons) row.reasons.push_back(r);
        } else if (!unmeasured_reasons.empty()) {
            row.result = CopperOverlapStatus::Unknown;
            row.finding = CopperOverlapFindingKind::NotMeasured;
            row.estimated_capacitance_pf = std::nullopt;
            row.reasons = std::move(unmeasured_reasons);
        } else {
            row.result = CopperOverlapStatus::Pass;
            row.finding = std::nullopt;
            row.estimated_capacitance_pf = measured_c_pf;
        }

        report.pairs.push_back(std::move(row));
    }

    return report;
}

std::string format_copper_overlap_json(const CopperOverlapReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{"
      << "\"model\":\"parallel_plate_estimate\","
      << "\"is_estimate\":true,"
      << "\"note\":\"Parallel-plate capacitance estimate only; excludes fringing fields, "
         "same-layer edge coupling, and via-barrel capacitance.\","
      << "\"nets\":{";
    bool first_net = true;
    for (const auto& [net, role] : report.nets) {
        if (!first_net) o << ",";
        first_net = false;
        o << json_str(net) << ":" << json_str(copper_overlap_role_name(role));
    }
    o << "},"
      << "\"passed\":" << report.count(CopperOverlapStatus::Pass) << ","
      << "\"failed\":" << report.count(CopperOverlapStatus::Fail) << ","
      << "\"unknown\":" << report.count(CopperOverlapStatus::Unknown) << ","
      << "\"pairs\":[";
    for (std::size_t i = 0; i < report.pairs.size(); ++i) {
        const auto& row = report.pairs[i];
        if (i > 0) o << ",";
        o << "\n    {"
          << "\"net_a\":" << json_str(row.net_a) << ","
          << "\"net_b\":" << json_str(row.net_b) << ","
          << "\"role_a\":" << (row.role_a ? json_str(copper_overlap_role_name(*row.role_a)) : "null") << ","
          << "\"role_b\":" << (row.role_b ? json_str(copper_overlap_role_name(*row.role_b)) : "null") << ","
          << "\"is_estimate\":true,"
          << "\"max_capacitance_pf\":" << fmt_num(row.max_capacitance_pf, 6) << ","
          << "\"estimated_capacitance_pf\":"
          << (row.estimated_capacitance_pf ? fmt_num(*row.estimated_capacitance_pf, 6) : "null") << ","
          << "\"overlap_area_mm2\":" << fmt_num(row.overlap_area_mm2, 6) << ","
          << "\"shielded_area_mm2\":" << fmt_num(row.shielded_area_mm2, 6) << ","
          << "\"result\":" << json_str(copper_overlap_status_name(row.result)) << ","
          << "\"finding\":"
          << (row.finding ? json_str(copper_overlap_finding_kind_name(*row.finding)) : "null") << ","
          << "\"layer_pairs\":[";
        for (std::size_t j = 0; j < row.layer_pairs.size(); ++j) {
            const auto& lp = row.layer_pairs[j];
            if (j > 0) o << ",";
            o << "{"
              << "\"layer_a\":" << json_str(lp.layer_a) << ","
              << "\"layer_b\":" << json_str(lp.layer_b) << ","
              << "\"overlap_area_mm2\":" << fmt_num(lp.overlap_area_mm2, 6) << ","
              << "\"shielded_area_mm2\":" << fmt_num(lp.shielded_area_mm2, 6) << ","
              << "\"dielectric_thickness_mm\":"
              << (lp.dielectric_thickness_mm ? fmt_num(*lp.dielectric_thickness_mm, 6) : "null") << ","
              << "\"effective_epsilon_r\":"
              << (lp.effective_epsilon_r ? fmt_num(*lp.effective_epsilon_r, 6) : "null") << ","
              << "\"estimated_capacitance_pf\":"
              << (lp.estimated_capacitance_pf ? fmt_num(*lp.estimated_capacitance_pf, 6) : "null") << ","
              << "\"shield_nets\":[";
            for (std::size_t k = 0; k < lp.shield_nets.size(); ++k) {
                if (k > 0) o << ",";
                o << json_str(lp.shield_nets[k]);
            }
            o << "]}";
        }
        o << "],\"reasons\":[";
        for (std::size_t r = 0; r < row.reasons.size(); ++r) {
            if (r > 0) o << ",";
            o << json_str(row.reasons[r]);
        }
        o << "]}";
    }
    o << (report.pairs.empty() ? "]" : "\n  ]") << "}";
    return o.str();
}

std::string render_copper_overlap_html(const CopperOverlapReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<p class=\"meta\">All capacitance values are parallel-plate <strong>estimates</strong> only "
      << "(C = eps_0 * A / sum(d_k / eps_r,k)). They exclude fringing fields, same-layer edge coupling, "
      << "and via-barrel capacitance.</p>\n";
    if (!report.nets.empty()) {
        o << "<h3>Marked Net Roles</h3>\n"
          << "<table><thead><tr><th>Net</th><th>Role</th></tr></thead><tbody>\n";
        for (const auto& [net, role] : report.nets) {
            o << "<tr><td><code>" << html_esc(net) << "</code></td><td><code>"
              << copper_overlap_role_name(role) << "</code></td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!report.pairs.empty()) {
        o << "<h3>Net Pair Overlap Capacitance Estimates</h3>\n"
          << "<table><thead><tr><th>Pair</th><th>Roles</th><th>Overlap Area (mm&sup2;)</th>"
          << "<th>Shielded Area (mm&sup2;)</th><th>Estimated Capacitance (pF)</th>"
          << "<th>Limit (pF)</th><th>Result</th><th>Code</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& row : report.pairs) {
            const std::string roles =
                std::string(row.role_a ? copper_overlap_role_name(*row.role_a) : "-") + " / " +
                std::string(row.role_b ? copper_overlap_role_name(*row.role_b) : "-");
            o << "<tr><td><code>" << html_esc(row.net_a) << "</code> / <code>" << html_esc(row.net_b)
              << "</code></td><td>" << html_esc(roles) << "</td><td class=\"num\">"
              << fmt_num(row.overlap_area_mm2, 4) << "</td><td class=\"num\">"
              << fmt_num(row.shielded_area_mm2, 4) << "</td><td class=\"num\">"
              << (row.estimated_capacitance_pf ? (fmt_num(*row.estimated_capacitance_pf, 4) + " (estimate)")
                                               : "unknown")
              << "</td><td class=\"num\">" << fmt_num(row.max_capacitance_pf, 4) << "</td><td>"
              << copper_overlap_status_name(row.result) << "</td><td>"
              << (row.finding ? copper_overlap_finding_kind_name(*row.finding) : "") << "</td><td>";
            for (std::size_t i = 0; i < row.reasons.size(); ++i) {
                if (i > 0) o << " ";
                o << html_esc(row.reasons[i]);
            }
            o << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    return o.str();
}

}  // namespace kr
