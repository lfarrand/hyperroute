// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Structure-aware libFuzzer harness (KR_LIBFUZZER=1) and CLI round-trip checker
// for native KiCad .kicad_pcb files (plan item 145).
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {
using namespace kr;

bool same_double(double a, double b) {
    return (std::isnan(a) && std::isnan(b)) || a == b;
}

bool same_opt_double(const std::optional<double>& a, const std::optional<double>& b) {
    if (a.has_value() != b.has_value()) return false;
    return !a.has_value() || same_double(*a, *b);
}

bool same_vec2(const Vec2& a, const Vec2& b) {
    return same_double(a.x, b.x) && same_double(a.y, b.y);
}

template<class T, class Pred>
bool same_pred(const std::vector<T>& a, const std::vector<T>& b, Pred pred) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), pred);
}

template<class T, class Key>
bool same(const std::vector<T>& a, const std::vector<T>& b, Key key) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [&](const T& x, const T& y) { return key(x) == key(y); });
}

bool same_pad(const KiCadPad& a, const KiCadPad& b) {
    return std::tie(a.footprint_ref, a.pad_number, a.uuid, a.net_id, a.net_name, a.pad_type,
                    a.pad_shape, a.copper_layers, a.pin_function, a.pin_type, a.locked,
                    a.zone_connect) ==
               std::tie(b.footprint_ref, b.pad_number, b.uuid, b.net_id, b.net_name, b.pad_type,
                        b.pad_shape, b.copper_layers, b.pin_function, b.pin_type, b.locked,
                        b.zone_connect) &&
           same_vec2(a.position_um, b.position_um) &&
           same_vec2(a.local_position_um, b.local_position_um) &&
           same_double(a.rotation_deg, b.rotation_deg) &&
           same_vec2(a.size_um, b.size_um) &&
           same_double(a.drill_um, b.drill_um) &&
           same_vec2(a.drill_offset_um, b.drill_offset_um) &&
           same_opt_double(a.thermal_gap_um, b.thermal_gap_um) &&
           same_opt_double(a.thermal_bridge_width_um, b.thermal_bridge_width_um) &&
           same_opt_double(a.package_length_um, b.package_length_um) &&
           same_opt_double(a.package_delay_ps, b.package_delay_ps);
}

bool same_segment(const KiCadSegment& a, const KiCadSegment& b) {
    return same_vec2(a.start_um, b.start_um) && same_vec2(a.end_um, b.end_um) &&
           same_double(a.width_um, b.width_um) &&
           std::tie(a.layer, a.net_id, a.net_name, a.uuid, a.locked) ==
               std::tie(b.layer, b.net_id, b.net_name, b.uuid, b.locked);
}

bool same_arc(const KiCadArc& a, const KiCadArc& b) {
    return same_segment(a, b) && same_vec2(a.mid_um, b.mid_um);
}

bool same_via(const KiCadVia& a, const KiCadVia& b) {
    return same_vec2(a.position_um, b.position_um) && same_double(a.size_um, b.size_um) &&
           same_double(a.drill_um, b.drill_um) &&
           same_double(a.backdrill_size_um, b.backdrill_size_um) &&
           std::tie(a.via_type, a.start_layer, a.end_layer, a.span_layers, a.net_name, a.net_id,
                    a.uuid, a.locked, a.free, a.remove_unused_layers, a.keep_end_layers, a.protection,
                    a.protection_raw, a.backdrill_start_layer, a.backdrill_end_layer, a.padstack_raw) ==
               std::tie(b.via_type, b.start_layer, b.end_layer, b.span_layers, b.net_name, b.net_id,
                        b.uuid, b.locked, b.free, b.remove_unused_layers, b.keep_end_layers,
                        b.protection, b.protection_raw, b.backdrill_start_layer, b.backdrill_end_layer,
                        b.padstack_raw);
}

bool same_stackup(const KiCadStackup& a, const KiCadStackup& b) {
    return std::tie(a.has_stackup, a.copper_finish, a.dielectric_constraints, a.missing_fields) ==
               std::tie(b.has_stackup, b.copper_finish, b.dielectric_constraints,
                        b.missing_fields) &&
           same_opt_double(a.board_thickness_um, b.board_thickness_um) &&
           same_pred(a.copper_layers, b.copper_layers,
                     [](const StackupCopperLayer& x, const StackupCopperLayer& y) {
                         return std::tie(x.layer_id, x.copper_order, x.stackup_index,
                                         x.canonical_name, x.type) ==
                                    std::tie(y.layer_id, y.copper_order, y.stackup_index,
                                             y.canonical_name, y.type) &&
                                same_opt_double(x.thickness_um, y.thickness_um);
                     }) &&
           same_pred(a.dielectrics, b.dielectrics,
                     [](const StackupDielectricLayer& x, const StackupDielectricLayer& y) {
                         return std::tie(x.stackup_index, x.sublayer_index, x.name, x.type,
                                         x.material, x.upper_copper_layer,
                                         x.lower_copper_layer) ==
                                    std::tie(y.stackup_index, y.sublayer_index, y.name, y.type,
                                             y.material, y.upper_copper_layer,
                                             y.lower_copper_layer) &&
                                same_opt_double(x.thickness_um, y.thickness_um) &&
                                same_opt_double(x.epsilon_r, y.epsilon_r) &&
                                same_opt_double(x.loss_tangent, y.loss_tangent);
                     }) &&
           same_pred(a.solder_masks, b.solder_masks,
                     [](const StackupMaskLayer& x, const StackupMaskLayer& y) {
                         return std::tie(x.stackup_index, x.name, x.type, x.material) ==
                                    std::tie(y.stackup_index, y.name, y.type, y.material) &&
                                same_opt_double(x.thickness_um, y.thickness_um) &&
                                same_opt_double(x.epsilon_r, y.epsilon_r) &&
                                same_opt_double(x.loss_tangent, y.loss_tangent);
                     });
}

bool same_zone(const KiCadZone& a, const KiCadZone& b) {
    auto key = [](const KiCadZone& z) {
        return std::tie(z.name, z.net_name, z.net_id, z.uuid, z.layers, z.is_keepout, z.priority,
                        z.connect_pads_mode, z.island_removal_mode);
    };
    auto polygon = [](const KiCadFilledPolygon& x, const KiCadFilledPolygon& y) {
        return std::tie(x.layer, x.net_name, x.zone_uuid, x.is_island) ==
                   std::tie(y.layer, y.net_name, y.zone_uuid, y.is_island) &&
               same_double(x.bbox_um.x0, y.bbox_um.x0) &&
               same_double(x.bbox_um.y0, y.bbox_um.y0) &&
               same_double(x.bbox_um.x1, y.bbox_um.x1) &&
               same_double(x.bbox_um.y1, y.bbox_um.y1) &&
               same_pred(x.pts_um, y.pts_um, same_vec2);
    };
    return key(a) == key(b) && same_double(a.clearance_um, b.clearance_um) &&
           same_double(a.min_thickness_um, b.min_thickness_um) &&
           same_double(a.thermal_gap_um, b.thermal_gap_um) &&
           same_double(a.thermal_bridge_width_um, b.thermal_bridge_width_um) &&
           same_double(a.hatch_pitch_um, b.hatch_pitch_um) &&
           same_pred(a.outline_um, b.outline_um, same_vec2) &&
           same_pred(a.cutouts_um, b.cutouts_um,
                     [](const auto& x, const auto& y) { return same_pred(x, y, same_vec2); }) &&
           same_pred(a.filled_polygons, b.filled_polygons, polygon);
}

bool pads_unmoved(const KiCadPcb& before, const KiCadPcb& after) {
    if (before.footprints.size() != after.footprints.size()) return false;
    for (std::size_t i = 0; i < before.footprints.size(); ++i) {
        const auto& pa = before.footprints[i].pads;
        const auto& pb = after.footprints[i].pads;
        if (pa.size() != pb.size()) return false;
        for (std::size_t j = 0; j < pa.size(); ++j) {
            if (!same_vec2(pa[j].position_um, pb[j].position_um) ||
                !same_vec2(pa[j].local_position_um, pb[j].local_position_um)) {
                return false;
            }
        }
    }
    return true;
}

// The verbatim tenting node, so that a report can name a tenting change.
std::string_view tenting(const KiCadPcb& board, const KiCadVia& via) {
    const auto* node = board.root.items.at(via.top_level_index).find("tenting");
    if (!node) return {};
    return std::string_view(board.raw_text).substr(node->byte_start, node->byte_end - node->byte_start);
}

// Byte offsets can change after a property or copper edit.
std::string difference(const KiCadPcb& a, const KiCadPcb& b) {
    auto board = [](const KiCadPcb& p) {
        return std::tie(p.format_version, p.generator, p.generator_version, p.uses_named_nets,
                        p.warnings);
    };
    if (board(a) != board(b)) return "board";
    if (!same_stackup(a.stackup, b.stackup)) return "stackup";
    if (!same(a.layers, b.layers, [](const KiCadLayer& l) {
            return std::tie(l.id, l.canonical_name, l.user_name, l.raw_type, l.kind,
                            l.is_copper, l.copper_order);
        })) return "layer";
    if (!same(a.nets, b.nets, [](const KiCadNet& n) { return std::tie(n.id, n.name); }))
        return "net";
    if (!same(a.properties, b.properties, [](const KiCadBoardProperty& p) {
            return std::tie(p.key, p.value);
        })) return "property";
    if (!same_pred(a.footprints, b.footprints, [](const KiCadFootprint& x, const KiCadFootprint& y) {
            return std::tie(x.library_id, x.reference, x.value, x.layer, x.uuid, x.locked,
                            x.dnp, x.exclude_from_bom) ==
                       std::tie(y.library_id, y.reference, y.value, y.layer, y.uuid, y.locked,
                                y.dnp, y.exclude_from_bom) &&
                   same_vec2(x.position_um, y.position_um) &&
                   same_double(x.rotation_deg, y.rotation_deg);
        })) return "footprint";
    for (std::size_t i = 0; i < a.footprints.size(); ++i) {
        const auto& fp = a.footprints[i];
        if (!same_pred(fp.pads, b.footprints[i].pads, same_pad)) return "pad on " + fp.reference;
    }
    if (!same_pred(a.segments, b.segments, same_segment)) return "segment";
    if (!same_pred(a.arcs, b.arcs, same_arc)) return "arc";
    for (std::size_t i = 0; i < std::min(a.vias.size(), b.vias.size()); ++i) {
        if (tenting(a, a.vias[i]) != tenting(b, b.vias[i])) return "via tenting";
    }
    if (!same_pred(a.vias, b.vias, same_via)) return "via";
    if (!same_pred(a.zones, b.zones, same_zone)) return "zone";
    return {};
}

#ifdef KR_LIBFUZZER

extern "C" size_t LLVMFuzzerMutate(uint8_t* data, size_t size, size_t max_size);

constexpr std::size_t kMaxFuzzInputBytes = 262144;
constexpr std::size_t kMaxTreeChildren = 64;
constexpr int kMaxSerializeDepth = 128;

constexpr std::array kTokens = {
    "kicad_pcb", "kicad_sch", "version", "generator", "general", "thickness", "layers",
    "signal", "power", "mixed", "user", "F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "B.Cu",
    "*.Cu", "F&B.Cu", "F.Mask", "B.Mask", "Edge.Cuts", "setup", "stackup", "layer", "type",
    "copper", "core", "prepreg", "dielectric 1", "addsublayer", "material", "FR4", "LPI",
    "epsilon_r", "loss_tangent", "copper_finish", "dielectric_constraints", "net", "net_name",
    "property", "footprint", "module", "pad", "thru_hole", "smd", "circle", "rect", "oval",
    "roundrect", "segment", "arc", "via", "blind", "micro", "zone",
    "tenting", "front", "back", "connect_pads", "thermal_gap", "thermal_bridge_width",
    "priority", "thru_hole_only", "solid", "mode",
};

constexpr std::array kSnippets = {
    R"((via (at 9 11) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net "GND")))",
    R"((via blind (at 10 7) (size 0.6) (drill 0.3) (layers "F.Cu" "In1.Cu") (net "SIG") (tenting (front yes) (back no))))",
    R"((via blind (at 12 7) (size 0.5) (drill 0.25) (layers "In1.Cu" "In2.Cu") (net "SIG")))",
    R"((via micro (at 11 9) (size 0.3) (drill 0.15) (layers "F.Cu" "In1.Cu") (net "SIG") (tenting (front no) (back yes)) (filling yes) (capping yes)))",
    R"((via (at 13 9) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "SIG") (backdrill (size 0.5) (layers "In2.Cu" "B.Cu"))))",
    R"((zone (net "GND") (layers "F.Cu" "In1.Cu" "B.Cu") (priority 1) (connect_pads (clearance 0.2)) (fill yes (thermal_gap 0.35) (thermal_bridge_width 0.4)) (polygon (pts (xy 1 1) (xy 17 1) (xy 17 17) (xy 1 17)))))",
    R"((zone (net "SIG") (layer "F.Cu") (priority 4) (connect_pads thru_hole_only (clearance 0.15)) (polygon (pts (xy 3 3) (xy 9 3) (xy 9 9) (xy 3 9)))))",
    R"((zone (net "GND") (layer "In1.Cu") (priority 2) (connect_pads (clearance 0.2)) (min_thickness 0.25) (polygon (pts (xy 3 3) (xy 15 3) (xy 15 15) (xy 3 15))) (filled_polygon (layer "In1.Cu") (pts (xy 4 4) (xy 14 4) (xy 14 14) (xy 4 14)))))",
    R"((zone (net "") (layers "F.Cu" "In2.Cu") (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed)) (polygon (pts (xy 6 6) (xy 9 6) (xy 9 9) (xy 6 9)))))",
    R"((zone (net "") (layer "F.Cu") (keepout (tracks not_allowed) (vias not_allowed) (pads not_allowed) (copperpour not_allowed) (footprints not_allowed)) (polygon (pts (xy 1 1) (xy 17 1) (xy 17 17) (xy 1 17))) (polygon (pts (xy 4 4) (xy 8 4) (xy 8 8) (xy 4 8))) (polygon (pts (arc (start 14 12) (mid 12 14) (end 10 12)) (arc (start 10 12) (mid 12 10) (end 14 12))))))",
    R"((layer "dielectric 4" (type "prepreg") (material "FR4") (thickness 0.15) (epsilon_r 4.2) (loss_tangent 0.018)))",
    R"((layer "F.Mask" (type "Top Solder Mask") (thickness 0.015) (material "LPI") (epsilon_r 3.8) (loss_tangent 0.02)))",
    R"((arc (start 5 7) (mid 7 5) (end 9 7) (width 0.25) (layer "In1.Cu") (net "SIG")))",
    R"((segment (start 5 7) (end 9 7) (width 0.2) (layer "F.Cu") (net "SIG")))",
    R"((property "Mutated" "Val (1) \"q\" \\ s"))",
};

bool needs_quotes(const std::string& s) {
    if (s.empty()) return true;
    for (unsigned char c : s) {
        if (c <= 0x20 || c >= 0x7f || c == '(' || c == ')' || c == '"' || c == '\\' || c == '#') {
            return true;
        }
    }
    return false;
}

void serialize_sexpr(const KiCadSExpr& node, std::string& out, std::size_t max_size, int depth = 0) {
    if (out.size() >= max_size || depth > kMaxSerializeDepth) return;
    if (!node.is_list) {
        if (node.quoted || needs_quotes(node.atom)) {
            out += quote_kicad_string(node.atom);
        } else {
            out += node.atom;
        }
        return;
    }
    out.push_back('(');
    for (std::size_t i = 0; i < node.items.size() && out.size() < max_size; ++i) {
        if (i > 0) out.push_back(' ');
        serialize_sexpr(node.items[i], out, max_size, depth + 1);
    }
    if (out.size() < max_size) out.push_back(')');
}

void collect_nodes(KiCadSExpr& node, std::vector<KiCadSExpr*>& lists,
                   std::vector<KiCadSExpr*>& atoms, int depth = 0) {
    if (depth > kMaxSerializeDepth || lists.size() + atoms.size() >= 1024) return;
    if (node.is_list) {
        lists.push_back(&node);
        for (auto& c : node.items) collect_nodes(c, lists, atoms, depth + 1);
    } else {
        atoms.push_back(&node);
    }
}

void mutate_tree(KiCadSExpr& root, std::mt19937& rng) {
    std::vector<KiCadSExpr*> lists;
    std::vector<KiCadSExpr*> atoms;
    collect_nodes(root, lists, atoms);
    if (lists.empty()) return;

    const unsigned op = rng() % 9;
    if (op == 0 && !atoms.empty()) {
        // Numeric atom mutation
        KiCadSExpr* target = atoms[rng() % atoms.size()];
        double v = 0.0;
        if (!target->quoted && parse_number(target->atom, v)) {
            static const std::array<const char*, 12> kNums = {
                "0", "-0", "1", "-1", "0.015", "0.25", "1.6", "4.2", "90", "-90",
                "1000000", "1e12",
            };
            if ((rng() % 2) == 0) {
                target->atom = kNums[rng() % kNums.size()];
            } else {
                const double delta = (static_cast<int>(rng() % 2001) - 1000) * 0.01;
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.6g", v + delta);
                target->atom = buf;
            }
        } else {
            target->atom = kTokens[rng() % kTokens.size()];
        }
    } else if (op == 1 && !atoms.empty()) {
        // Dictionary token substitution
        KiCadSExpr* target = atoms[rng() % atoms.size()];
        target->atom = kTokens[rng() % kTokens.size()];
        target->quoted = (rng() % 2) == 0;
    } else if (op == 2) {
        // Duplicate child inside a list
        KiCadSExpr* list = lists[rng() % lists.size()];
        if (list->items.size() >= 2 && list->items.size() < kMaxTreeChildren) {
            const std::size_t idx = 1 + (rng() % (list->items.size() - 1));
            KiCadSExpr copy = list->items[idx];
            list->items.insert(list->items.begin() + static_cast<std::ptrdiff_t>(idx),
                               std::move(copy));
        }
    } else if (op == 3) {
        // Delete a child from a list
        KiCadSExpr* list = lists[rng() % lists.size()];
        if (list->items.size() >= 2) {
            const std::size_t idx = 1 + (rng() % (list->items.size() - 1));
            list->items.erase(list->items.begin() + static_cast<std::ptrdiff_t>(idx));
        }
    } else if (op == 4) {
        // Swap two sibling subtrees
        KiCadSExpr* list = lists[rng() % lists.size()];
        if (list->items.size() >= 3) {
            const std::size_t i = 1 + (rng() % (list->items.size() - 1));
            const std::size_t j = 1 + (rng() % (list->items.size() - 1));
            std::swap(list->items[i], list->items[j]);
        }
    } else if (op == 5) {
        // Insert a structured KiCad subtree (via, zone, stackup layer, arc, segment, property)
        const char* snip = kSnippets[rng() % kSnippets.size()];
        KiCadSExpr sub = parse_kicad_sexpr(snip);
        KiCadSExpr* dest = &root;
        if (sub.head() == "layer") {
            for (auto* l : lists) {
                if (l->head() == "stackup") {
                    dest = l;
                    break;
                }
            }
        }
        if (dest->items.size() < kMaxTreeChildren) {
            const std::size_t pos =
                dest->items.empty() ? 0 : 1 + (rng() % dest->items.size());
            dest->items.insert(dest->items.begin() + static_cast<std::ptrdiff_t>(pos),
                               std::move(sub));
        }
    } else if (op == 6 && !atoms.empty()) {
        // Quoted string with escapes / special characters
        static const std::array<const char*, 6> kStrings = {
            "A", "B (rev 2)", "Label \"C\" \\ test", "line1\nline2", "", "F.Cu",
        };
        KiCadSExpr* target = atoms[rng() % atoms.size()];
        target->atom = kStrings[rng() % kStrings.size()];
        target->quoted = true;
    } else if (op == 7 && root.head() == "kicad_pcb") {
        // Put a malformed header first, even if the seed already has a version.
        root.items.insert(root.items.begin() + 1, parse_kicad_sexpr("(version invalid_header)"));
    } else if (!root.items.empty() && !root.items[0].is_list) {
        // Toggle root token or yes/no flag
        if ((rng() % 4) == 0) {
            root.items[0].atom = (rng() % 2) == 0 ? "kicad_sch" : "unknown_root";
            root.items[0].quoted = false;
        } else if (!atoms.empty()) {
            KiCadSExpr* target = atoms[rng() % atoms.size()];
            target->atom = (target->atom == "yes") ? "no" : "yes";
            target->quoted = false;
        }
    }
}

extern "C" size_t LLVMFuzzerCustomMutator(uint8_t* data, size_t size, size_t max_size,
                                          unsigned int seed) {
    if (max_size == 0) return 0;
    std::mt19937 rng(seed);
    if (size == 0 || (rng() % 100) < 15) {
        return LLVMFuzzerMutate(data, size, max_size);
    }
    try {
        KiCadSExpr root =
            parse_kicad_sexpr(std::string_view(reinterpret_cast<const char*>(data), size));
        const unsigned rounds = 1 + (rng() % 3);
        for (unsigned r = 0; r < rounds; ++r) mutate_tree(root, rng);
        std::string out;
        out.reserve(std::min<std::size_t>(max_size, size + 256));
        serialize_sexpr(root, out, max_size);
        if (out.empty() || out.size() > max_size) {
            return LLVMFuzzerMutate(data, size, max_size);
        }
        std::memcpy(data, out.data(), out.size());
        return out.size();
    } catch (const ParseError&) {
        return LLVMFuzzerMutate(data, size, max_size);
    }
}

extern "C" size_t LLVMFuzzerCustomCrossOver(const uint8_t* data1, size_t size1,
                                            const uint8_t* data2, size_t size2, uint8_t* out,
                                            size_t max_out_size, unsigned int seed) {
    if (max_out_size == 0 || size1 == 0) return 0;
    std::mt19937 rng(seed);
    try {
        KiCadSExpr t1 =
            parse_kicad_sexpr(std::string_view(reinterpret_cast<const char*>(data1), size1));
        KiCadSExpr t2 =
            parse_kicad_sexpr(std::string_view(reinterpret_cast<const char*>(data2), size2));
        std::vector<KiCadSExpr*> lists1, atoms1, lists2, atoms2;
        collect_nodes(t1, lists1, atoms1);
        collect_nodes(t2, lists2, atoms2);
        if (!lists1.empty() && lists2.size() > 1) {
            KiCadSExpr* dst = lists1[rng() % lists1.size()];
            const KiCadSExpr* src = lists2[1 + (rng() % (lists2.size() - 1))];
            if (dst->items.size() < kMaxTreeChildren) {
                const std::size_t pos =
                    dst->items.empty() ? 0 : 1 + (rng() % dst->items.size());
                dst->items.insert(dst->items.begin() + static_cast<std::ptrdiff_t>(pos), *src);
            }
        }
        std::string serialized;
        serialized.reserve(std::min<std::size_t>(max_out_size, size1 + 256));
        serialize_sexpr(t1, serialized, max_out_size);
        if (!serialized.empty() && serialized.size() <= max_out_size) {
            std::memcpy(out, serialized.data(), serialized.size());
            return serialized.size();
        }
    } catch (const ParseError&) {
        // Keep malformed parents eligible for byte mutation.
        const std::size_t n = std::min(size1, max_out_size);
        std::memcpy(out, data1, n);
        return LLVMFuzzerMutate(out, n, max_out_size);
    }
    return 0;
}

// A board can omit its version, but a present value must fit the supported KiCad 10 range.
bool invalid_version(const KiCadSExpr& ver) {
    if (ver.size() != 2 || ver.items[1].is_list || ver.items[1].quoted) return true;
    const auto& text = ver.items[1].atom;
    int value = 0;
    const auto* end = text.data() + text.size();
    const auto res = std::from_chars(text.data(), end, value);
    return res.ptr != end || res.ec != std::errc{} || value < 0 ||
           value > kMaxSupportedKiCadPcbVersion;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > kMaxFuzzInputBytes) return 0;
    const std::string_view sv(reinterpret_cast<const char*>(data), size);

    KiCadPcb pcb;
    try {
        pcb = read_kicad_pcb(sv);
    } catch (const ParseError& e) {
        const std::string_view msg(e.what());
        if (msg.empty()) std::abort();
        // Assert refusal names the unexpected root token when the input is a valid S-expression.
        try {
            KiCadSExpr root = parse_kicad_sexpr(sv);
            if (!root.head().empty() && root.head() != "kicad_pcb" &&
                msg.find(root.head()) == std::string_view::npos) {
                std::cerr << "refusal omitted root token '" << root.head() << "': " << msg << '\n';
                std::abort();
            }
            if (root.head() == "kicad_pcb") {
                const auto versions = root.find_all("version");
                if (versions.size() > 1) {
                    if (msg.find("version") == std::string_view::npos) std::abort();
                } else if (!versions.empty() && invalid_version(*versions.front())) {
                    const auto* ver = versions.front();
                    if (msg.find("version") == std::string_view::npos) std::abort();
                    if (ver->size() == 2 && !ver->items[1].is_list && !ver->items[1].quoted &&
                        msg.find(ver->items[1].atom) == std::string_view::npos) {
                        std::abort();
                    }
                }
            }
        } catch (const ParseError&) {
            return 0;  // A syntax error has no complete tree to inspect.
        }
        return 0;
    } catch (const std::invalid_argument& e) {
        // The reader uses invalid_argument for an incomplete copper arc only.
        if (std::string_view(e.what()) != "incomplete KiCad copper arc") throw;
        return 0;
    }
    const auto versions = pcb.root.find_all("version");
    if (versions.size() > 1 || (!versions.empty() && invalid_version(*versions.front()))) std::abort();

    // Invariant 1: unchanged write is byte-identical and re-reads to the identical model.
    const std::string unchanged = pcb.write_with_edits({});
    if (unchanged != sv) {
        std::cerr << "unchanged write differs\n";
        std::abort();
    }
    const KiCadPcb reread = read_kicad_pcb(unchanged);
    if (const auto diff = difference(pcb, reread); !diff.empty()) {
        std::cerr << "unchanged readback mismatch: " << diff << '\n';
        std::abort();
    }
    if (!pads_unmoved(pcb, reread)) {
        std::cerr << "pad moved on unchanged readback\n";
        std::abort();
    }

    // Invariant 2: property upsert + optional pad zone_connect edit preserves all pad positions
    // and round-trips cleanly.
    {
        KiCadEditSet edits;
        edits.upsert_properties.push_back({"Revision", "Fuzz (v1) \"q\" \\ s"});
        bool edited_pad = false;
        std::size_t edited_fp_idx = 0;
        std::size_t edited_pad_idx = 0;
        for (std::size_t fi = 0; fi < pcb.footprints.size() && !edited_pad; ++fi) {
            const auto& fp = pcb.footprints[fi];
            if (fp.reference.empty()) continue;
            for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
                const auto& pad = fp.pads[pi];
                if (pad.pad_number.empty() || pad.pad_number.find('@') != std::string::npos ||
                    pad.byte_end <= pad.byte_start + 1 ||
                    pad.byte_end > pcb.raw_text.size()) {
                    continue;
                }
                if (!std::isfinite(pad.position_um.x) || !std::isfinite(pad.position_um.y)) {
                    continue;
                }
                int close_matches = 0;
                for (const auto& ofp : pcb.footprints) {
                    if (ofp.reference != fp.reference) continue;
                    for (const auto& opad : ofp.pads) {
                        if (opad.pad_number == pad.pad_number &&
                            norm(opad.position_um - pad.position_um) <= 150.0) {
                            ++close_matches;
                        }
                    }
                }
                if (close_matches == 1) {
                    edits.set_pad_zone_connect.push_back(
                        {fp.reference, pad.pad_number, 1, pad.position_um});
                    edits.set_pad_thermal_relief.push_back(
                        {fp.reference, pad.pad_number, 200., 300., pad.position_um});
                    edited_fp_idx = fi;
                    edited_pad_idx = pi;
                    edited_pad = true;
                    break;
                }
            }
        }
        KiCadPcb edited = read_kicad_pcb(pcb.write_with_edits(edits));
        if (!pads_unmoved(pcb, edited)) std::abort();
        const auto revision = std::find_if(edited.properties.begin(), edited.properties.end(),
                                           [](const auto& p) { return p.key == "Revision"; });
        if (revision == edited.properties.end() || revision->value != edits.upsert_properties[0].value)
            std::abort();
        if (edited_pad) {
            const auto& pad = edited.footprints[edited_fp_idx].pads[edited_pad_idx];
            if (pad.zone_connect != 1 || pad.thermal_gap_um != 200. || pad.thermal_bridge_width_um != 300.)
                std::abort();
        }
        const KiCadPcb edited_reread = read_kicad_pcb(edited.write_with_edits({}));
        if (const auto diff = difference(edited, edited_reread); !diff.empty()) {
            std::cerr << "post-edit readback mismatch: " << diff << '\n';
            std::abort();
        }
        // Undo only the requested fields in the model and compare every other field.
        if (edited_pad) {
            const auto& original = pcb.footprints[edited_fp_idx].pads[edited_pad_idx];
            auto& pad = edited.footprints[edited_fp_idx].pads[edited_pad_idx];
            pad.zone_connect = original.zone_connect;
            pad.thermal_gap_um = original.thermal_gap_um;
            pad.thermal_bridge_width_um = original.thermal_bridge_width_um;
        }
        const auto old = std::find_if(pcb.properties.begin(), pcb.properties.end(),
                                      [](const auto& p) { return p.key == "Revision"; });
        if (old == pcb.properties.end()) edited.properties.erase(revision);
        else revision->value = old->value;
        if (!difference(pcb, edited).empty()) std::abort();
    }

    // Invariant 3: append vias and nested zones without changing existing copper.
    const auto copper = pcb.copper_layer_names();
    // Compare appended objects only when the board has an unambiguous layer and net table.
    if (const auto* fonts = pcb.root.find("embedded_fonts"); fonts && fonts != &pcb.root.items.back())
        return 0;
    for (auto it = copper.begin(); it != copper.end(); ++it) {
        if (it->find_first_of("*?") != std::string::npos || std::find(copper.begin(), it, *it) != it)
            return 0;
    }
    std::string net_name;
    int net_id = -1;
    for (const auto& n : pcb.nets) {
        if (!n.name.empty()) {
            net_name = n.name;
            net_id = n.id;
            break;
        }
    }
    if (copper.size() >= 2 && !net_name.empty()) {
        if (net_id < 0 || std::count_if(pcb.nets.begin(), pcb.nets.end(), [&](const auto& n) {
                return n.name == net_name || n.id == net_id;
            }) != 1) return 0;
        KiCadEditSet ce;
        KiCadVia v_thru;
        v_thru.position_um = {10000.0, 10000.0};
        v_thru.size_um = 800.0;
        v_thru.drill_um = 400.0;
        v_thru.via_type = "through";
        v_thru.start_layer = copper.front();
        v_thru.end_layer = copper.back();
        v_thru.net_name = net_name;
        ce.add_vias.push_back(v_thru);

        if (copper.size() >= 3) {
            KiCadVia v_blind = v_thru;
            v_blind.position_um = {12000.0, 10000.0};
            v_blind.size_um = 600.0;
            v_blind.drill_um = 300.0;
            v_blind.via_type = "blind";
            v_blind.start_layer = copper[0];
            v_blind.end_layer = copper[1];
            ce.add_vias.push_back(v_blind);
            KiCadVia micro = v_blind;
            micro.via_type = "micro";
            micro.position_um = {13000., 10000.};
            micro.size_um = 300.;
            micro.drill_um = 150.;
            ce.add_vias.push_back(micro);
        }
        if (copper.size() >= 4) {
            KiCadVia v_buried = v_thru;
            v_buried.position_um = {14000.0, 10000.0};
            v_buried.size_um = 500.0;
            v_buried.drill_um = 250.0;
            v_buried.via_type = "buried";
            v_buried.start_layer = copper[1];
            v_buried.end_layer = copper[2];
            ce.add_vias.push_back(v_buried);
        }

        KiCadZone z;
        z.net_name = net_name;
        z.layers = {copper.front()};
        if (copper.size() >= 3) z.layers = {copper.front(), copper[1], copper.back()};
        z.thermal_gap_um = 350.;
        z.thermal_bridge_width_um = 400.;
        z.priority = 1;
        z.clearance_um = 200.0;
        z.min_thickness_um = 250.0;
        z.outline_um = {{2000.0, 2000.0}, {8000.0, 2000.0}, {8000.0, 8000.0}, {2000.0, 8000.0}};
        ce.add_zones.push_back(z);

        z.layers = {copper.front()};
        z.priority = 3;
        z.connect_pads_mode = "thru_hole_only";
        z.outline_um = {{3000., 3000.}, {6000., 3000.}, {6000., 6000.}, {3000., 6000.}};
        ce.add_zones.push_back(z);

        KiCadPcb after = read_kicad_pcb(pcb.write_with_edits(ce));
        if (!pads_unmoved(pcb, after)) {
            std::cerr << "pad moved after via/zone edit\n";
            std::abort();
        }
        if (after.vias.size() != pcb.vias.size() + ce.add_vias.size() ||
            after.zones.size() != pcb.zones.size() + ce.add_zones.size()) {
            std::cerr << "added via/zone count mismatch\n";
            std::abort();
        }
        if (!same_stackup(pcb.stackup, after.stackup)) {
            std::cerr << "stackup changed after via/zone edit\n";
            std::abort();
        }
        const KiCadPcb after_reread = read_kicad_pcb(after.write_with_edits({}));
        if (const auto diff = difference(after, after_reread); !diff.empty()) {
            std::cerr << "post-copper readback mismatch: " << diff << '\n';
            std::abort();
        }
        for (std::size_t i = 0; i < ce.add_vias.size(); ++i) {
            auto& expected = ce.add_vias[i];
            const auto& actual = after.vias[pcb.vias.size() + i];
            expected.net_id = net_id;
            expected.uuid = actual.uuid;
            if (expected.via_type == "buried") expected.via_type = "blind";
            expected.span_layers = expected.via_type == "through" ? copper :
                std::vector<std::string>{expected.start_layer, expected.end_layer};
            if (!same_via(expected, actual)) std::abort();
        }
        for (std::size_t i = 0; i < ce.add_zones.size(); ++i) {
            auto& expected = ce.add_zones[i];
            const auto& actual = after.zones[pcb.zones.size() + i];
            expected.net_id = net_id;
            expected.uuid = actual.uuid;
            if (!same_zone(expected, actual)) std::abort();
        }
        after.vias.resize(pcb.vias.size());
        after.zones.resize(pcb.zones.size());
        if (!difference(pcb, after).empty()) std::abort();
    }

    return 0;
}

#else

void check(const KiCadPcb& expected, const KiCadPcb& actual) {
    const auto field = difference(expected, actual);
    if (!field.empty()) throw std::runtime_error("readback mismatch: " + field);
}

void roundtrip(KiCadPcb board, const std::filesystem::path& copies = {}) {
    if (board.nets.empty()) throw std::runtime_error("no nets to check");
    if (!copies.empty() && !std::filesystem::create_directory(copies))
        throw std::runtime_error("output directory already exists");

    const auto text = board.write_with_edits({});
    if (text != board.raw_text) throw std::runtime_error("unchanged write differs");
    const auto unchanged = read_kicad_pcb(text);
    if (!pads_unmoved(board, unchanged)) throw std::runtime_error("pad moved on unchanged write");
    check(board, unchanged);
    std::cout << "readback unchanged\n";

    // Exercise both insertion and replacement. Set the expected value independently.
    int mode = 0;
    for (const std::string value : {"A", "B (rev 2)", "Label \"C\" \\ test"}) {
        KiCadEditSet edits;
        edits.upsert_properties.push_back({"Revision", value});
        auto fp = std::find_if(board.footprints.begin(), board.footprints.end(),
                               [](const auto& f) { return !f.pads.empty(); });
        if (fp == board.footprints.end()) throw std::runtime_error("no pad to edit");
        auto& pad = fp->pads.front();
        edits.set_pad_zone_connect.push_back({pad.footprint_ref, pad.pad_number, mode, pad.position_um});
        auto actual = read_kicad_pcb(board.write_with_edits(edits));
        if (!pads_unmoved(board, actual)) throw std::runtime_error("pad moved after edit");
        auto property = std::find_if(board.properties.begin(), board.properties.end(),
                                     [](const auto& p) { return p.key == "Revision"; });
        if (property == board.properties.end()) board.properties.push_back({"Revision", value});
        else property->value = value;
        pad.zone_connect = mode;
        check(board, actual);
        if (!copies.empty()) {
            std::ofstream stream(copies / (std::to_string(mode) + ".kicad_pcb"), std::ios::binary);
            stream.exceptions(std::ios::failbit | std::ios::badbit);
            stream << actual.raw_text;
            stream.close();
        }
        board = std::move(actual);
        std::cout << "readback edit " << mode << '\n';
        ++mode;
    }
}

std::string fmt_opt(const std::optional<double>& v) {
    if (!v.has_value()) return "none";
    std::ostringstream os;
    os << std::setprecision(12) << *v;
    return os.str();
}

std::string fmt_str(const std::string& s) { return s.empty() ? "none" : s; }

// The geometry fixtures use whole micrometres and quarter turns.
// Report the physical pads separately, including pads with the same number.
void geometry(const KiCadPcb& board) {
    std::cout << std::setprecision(17);
    std::cout << "copper";
    for (const auto& layer : board.copper_layer_names()) std::cout << ' ' << layer;
    std::cout << '\n';
    for (const auto& net : board.nets)
        if (!net.name.empty()) std::cout << "net " << net.name << '\n';
    for (const auto& p : board.properties)
        std::cout << "property " << p.key << '=' << p.value << '\n';
    if (board.stackup.has_stackup) {
        std::cout << "stackup_meta " << fmt_opt(board.stackup.board_thickness_um) << ' '
                  << fmt_str(board.stackup.copper_finish) << ' '
                  << (board.stackup.dielectric_constraints.has_value()
                          ? (*board.stackup.dielectric_constraints ? "yes" : "no")
                          : "none")
                  << '\n';
        for (const auto& c : board.stackup.copper_layers) {
            std::cout << "stackup_copper " << c.canonical_name << ' ' << c.type << ' '
                      << fmt_opt(c.thickness_um) << '\n';
        }
        for (const auto& d : board.stackup.dielectrics) {
            std::cout << "stackup_dielectric " << d.name << ' ' << d.sublayer_index << ' '
                      << fmt_str(d.type) << ' ' << fmt_str(d.material) << ' '
                      << fmt_opt(d.thickness_um) << ' ' << fmt_opt(d.epsilon_r) << ' '
                      << fmt_opt(d.loss_tangent) << ' ' << fmt_str(d.upper_copper_layer) << ' '
                      << fmt_str(d.lower_copper_layer) << '\n';
        }
        for (const auto& m : board.stackup.solder_masks) {
            std::cout << "stackup_mask " << m.name << ' ' << fmt_str(m.type) << ' '
                      << fmt_str(m.material) << ' ' << fmt_opt(m.thickness_um) << ' '
                      << fmt_opt(m.epsilon_r) << ' ' << fmt_opt(m.loss_tangent) << '\n';
        }
    }
    for (const auto& fp : board.footprints) {
        std::cout << "part " << fp.reference << ' ' << fp.layer << ' ' << fp.position_um.x
                  << ' ' << fp.position_um.y << ' ' << fp.rotation_deg << '\n';
        for (const auto& pad : fp.pads) {
            if (pad.zone_connect)
                std::cout << "zone_connect " << fp.reference << ' ' << pad.pad_number << ' '
                          << *pad.zone_connect << '\n';
            std::cout << "pad " << fp.reference << ' ' << pad.pad_number << ' ' << pad.net_name
                      << ' ' << pad.position_um.x << ' ' << pad.position_um.y << ' '
                      << pad.size_um.x << ' ' << pad.size_um.y << ' '
                      << std::fmod(pad.rotation_deg + 360, 360)
                      << ' ' << pad.pad_shape << ' ' << pad.drill_um;
            for (const auto& layer : pad.copper_layers) std::cout << ' ' << layer;
            std::cout << '\n';
        }
    }
    for (const auto& a : board.arcs) {
        std::cout << "arc " << a.net_name << ' ' << a.layer << ' ' << a.start_um.x << ' '
                  << a.start_um.y << ' ' << a.mid_um.x << ' ' << a.mid_um.y << ' '
                  << a.end_um.x << ' ' << a.end_um.y << ' ' << a.width_um << '\n';
    }
    for (const auto& s : board.segments) {
        std::cout << "segment " << s.net_name << ' ' << s.layer << ' ' << s.start_um.x << ' '
                  << s.start_um.y << ' ' << s.end_um.x << ' ' << s.end_um.y << ' ' << s.width_um << '\n';
    }
    for (const auto& v : board.vias) {
        std::cout << "via " << v.net_name << ' ' << v.via_type << ' ' << v.start_layer << ' '
                  << v.end_layer << ' ' << v.position_um.x << ' ' << v.position_um.y << ' '
                  << v.size_um << ' ' << v.drill_um;
        for (const auto& layer : v.span_layers) std::cout << ' ' << layer;
        std::cout << '\n';
    }
    for (const auto& z : board.zones) {
        std::cout << "zone " << (z.is_keepout ? "keepout" : "copper") << ' '
                  << fmt_str(z.net_name) << ' ' << z.priority << ' '
                  << z.clearance_um << ' ' << z.min_thickness_um << ' ';
        for (std::size_t i = 0; i < z.layers.size(); ++i) {
            if (i > 0) std::cout << ',';
            std::cout << z.layers[i];
        }
        std::cout << " outline";
        for (const auto& pt : z.outline_um) std::cout << ' ' << pt.x << ',' << pt.y;
        std::cout << " filled " << z.filled_polygons.size();
        for (const auto& fp : z.filled_polygons) {
            std::cout << ' ' << fp.layer;
            for (const auto& pt : fp.pts_um) std::cout << ' ' << pt.x << ',' << pt.y;
        }
        std::cout << '\n';
    }
}

void move_sensor(KiCadPcb board, const std::filesystem::path& copies) {
    auto fp = std::find_if(board.footprints.begin(), board.footprints.end(),
                           [](const auto& f) { return f.reference == "U1"; });
    if (fp == board.footprints.end()) throw std::runtime_error("missing U1");
    const auto& node = board.root.items.at(fp->top_level_index);
    const auto* at = node.find("at");
    if (!at || at->size() < 3) throw std::runtime_error("missing U1 position");

    // Change only the two coordinates of the footprint, not a child pad or label.
    auto raw = board.raw_text.substr(node.byte_start, node.byte_end - node.byte_start);
    raw.replace(at->items[1].byte_start - node.byte_start,
                at->items[2].byte_end - at->items[1].byte_start, "14.25 12.5");
    KiCadEditSet edits;
    edits.replace_top_level_raw.emplace_back(fp->top_level_index, raw);
    const auto text = board.write_with_edits(edits);
    const auto actual = read_kicad_pcb(text);

    const Vec2 target{14250, 12500};
    const auto delta = target - fp->position_um;
    fp->position_um = target;
    for (auto& pad : fp->pads) pad.position_um = pad.position_um + delta;
    check(board, actual);

    if (!std::filesystem::create_directory(copies))
        throw std::runtime_error("output directory already exists");
    std::ofstream stream(copies / "moved.kicad_pcb", std::ios::binary);
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream << text;
    stream.close();
}

void refusal() {
    try {
        (void)read_kicad_pcb("(kicad_sch (version 20250114))");
    } catch (const ParseError& e) {
        if (std::string_view(e.what()).find("kicad_sch") == std::string_view::npos) throw;
        std::cout << "refused kicad_sch\n";
        return;
    }
    throw std::runtime_error("accepted a schematic as a board");
}
#endif
}  // namespace

#ifndef KR_LIBFUZZER
int main(int argc, char** argv) {
    const std::string_view command = argc > 1 ? argv[1] : "";
    const bool copies = command == "--copies" || command == "--move";
    const bool report = command == "--geometry";
    if ((copies && (argc != 4 || !*argv[3])) || (report && argc != 3) ||
        (!copies && !report && argc != 2 && argc != 3)) {
        std::cerr << "Usage: fuzz_kicad_pcb BOARD [READBACK] | --copies BOARD NEW_DIR | --refusal\n"
                     "       fuzz_kicad_pcb --move BOARD NEW_DIR | --geometry BOARD\n";
        return 2;
    }
    try {
        if (command == "--move") {
            move_sensor(read_kicad_pcb_file(argv[2]), argv[3]);
        } else if (report) {
            geometry(read_kicad_pcb_file(argv[2]));
        } else if (copies) {
            KiCadPcb input;
            try {
                input = read_kicad_pcb_file(argv[2]);
            } catch (const ParseError& e) {
                // Only an initial parse error is a refusal. A bad edit is a failure.
                std::cerr << argv[2] << ": refused: " << e.what() << '\n';
                return 3;
            }
            roundtrip(std::move(input), argv[3]);
        } else if (argc == 3) {
            check(kr::read_kicad_pcb_file(argv[1]), kr::read_kicad_pcb_file(argv[2]));
        } else if (command == "--refusal") {
            refusal();
        } else {
            roundtrip(read_kicad_pcb_file(argv[1]));
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << ((copies || report) ? argv[2] : argv[1]) << ": " << e.what() << '\n';
        return 1;
    }
}
#endif
