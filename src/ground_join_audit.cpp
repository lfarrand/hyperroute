// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ground_join_audit.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>

#include "copper_graph.hpp"
#include "kr/part_data.hpp"

namespace kr {

namespace {

using detail::CopperEdge;
using detail::CopperGraph;
using detail::CopperLayerMask;
using detail::CopperLinks;
using detail::CopperNode;
using detail::CopperObjectType;
using detail::CopperPart;
using detail::CopperReach;

constexpr std::size_t kMaxJoinsPerPair = 256;

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char c : sv) {
        out.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c);
    }
    return out;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char c : sv) {
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c);
    }
    return out;
}

std::string_view trim_ascii(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        sv.remove_suffix(1);
    return sv;
}

bool contains_ci(std::string_view haystack, std::string_view needle_lower) {
    return to_lower_ascii(haystack).find(needle_lower) != std::string::npos;
}

std::string ref_alpha_prefix(std::string_view ref) {
    std::string out;
    for (const char c : ref) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        else break;
    }
    return out;
}

bool ref_has_prefix_and_digit(std::string_view ref, std::string_view prefix_upper) {
    if (ref.size() <= prefix_upper.size()) return false;
    if (to_upper_ascii(ref.substr(0, prefix_upper.size())) != prefix_upper) return false;
    return std::isdigit(static_cast<unsigned char>(ref[prefix_upper.size()])) != 0;
}

bool is_unconnected_net(std::string_view net) {
    if (net.empty()) return true;
    const std::string low = to_lower_ascii(net);
    return low.rfind("unconnected-", 0) == 0;
}

std::string_view strip_sheet_prefix(std::string_view net) {
    const std::size_t slash = net.rfind('/');
    return slash == std::string_view::npos ? net : net.substr(slash + 1);
}

bool has_signal_control_suffix(std::string_view up) {
    static constexpr std::string_view kSuffixes[] = {
        "_EN", "_PG", "_PGOOD", "_OK", "_FAULT", "_FLT", "_ALERT", "_INT", "_IRQ", "_DET", "_DETECT",
        "_SENSE", "_SW", "_CLK", "_SDA", "_SCL", "_TX", "_RX", "_RST", "_RESET", "_CS", "_SS",
        "_MISO", "_MOSI", "_PWM", "_FB", "_COMP", "_STAT", "_LED", "_BTN", "_KEY", "_MON",
    };
    for (const std::string_view s : kSuffixes) {
        if (up.size() > s.size() && up.substr(up.size() - s.size()) == s) return true;
    }
    return false;
}

bool is_auto_ground_net(std::string_view net) {
    if (is_unconnected_net(net)) return false;
    const std::string up = to_upper_ascii(strip_sheet_prefix(net));
    if (up.empty() || has_signal_control_suffix(up)) return false;
    static constexpr std::string_view kExact[] = {
        "GND",     "AGND",    "DGND",    "PGND",    "GNDA",    "GNDD",    "GNDP",   "SGND",
        "CGND",    "FGND",    "EGND",    "MGND",    "HGND",    "LGND",    "GNDS",   "GND_REF",
        "GND_ISO", "VSS",     "AVSS",    "DVSS",    "VSSA",    "VSSD",    "0V",     "EARTH",
        "PE",      "CHASSIS", "SHIELD",  "COM",     "RTN",     "RETURN",
    };
    for (const std::string_view tok : kExact) {
        if (up == tok) return true;
    }
    if (up.find("GND") != std::string::npos || up.find("VSS") != std::string::npos) return true;
    if (up.find("CHASSIS") != std::string::npos || up.find("EARTH") != std::string::npos ||
        up.find("SHIELD") != std::string::npos) {
        return true;
    }
    return false;
}

std::string child_atom(const KiCadSExpr* node, std::string_view key) {
    const KiCadSExpr* field = node ? node->find(key) : nullptr;
    return field ? field->atom_at(1) : "";
}

// ---------------------------------------------------------------------------
// Assembly variant discovery & resolution
// ---------------------------------------------------------------------------

struct EffectivePart {
    std::string reference;
    std::string value;
    std::string library_id;
    bool dnp = false;
};

std::vector<std::string> collect_board_variants(const KiCadPcb& pcb) {
    std::set<std::string> names;
    if (const KiCadSExpr* list = pcb.root.find("variants")) {
        for (const KiCadSExpr* v : list->find_all("variant")) {
            const std::string name = child_atom(v, "name");
            if (!trim_ascii(name).empty()) names.insert(name);
        }
    }
    for (const auto& fp : pcb.footprints) {
        if (fp.top_level_index >= pcb.root.size()) continue;
        const KiCadSExpr& node = pcb.root.items[fp.top_level_index];
        for (const KiCadSExpr* v : node.find_all("variant")) {
            const std::string name = child_atom(v, "name");
            if (!trim_ascii(name).empty()) names.insert(name);
        }
    }
    std::vector<std::string> out;
    out.emplace_back("");  // Base assembly always comes first.
    out.insert(out.end(), names.begin(), names.end());
    return out;
}

EffectivePart resolve_effective_part(const KiCadPcb& pcb, const KiCadFootprint& fp, const std::string& variant) {
    EffectivePart eff;
    eff.reference = fp.reference;
    eff.value = fp.value;
    eff.library_id = fp.library_id;
    eff.dnp = fp.dnp;
    if (variant.empty() || fp.top_level_index >= pcb.root.size()) return eff;
    const KiCadSExpr& node = pcb.root.items[fp.top_level_index];
    const KiCadSExpr* selected = nullptr;
    for (const KiCadSExpr* v : node.find_all("variant")) {
        if (child_atom(v, "name") == variant) {
            selected = v;
            break;
        }
    }
    if (!selected) return eff;
    for (const KiCadSExpr* field : selected->find_all("field")) {
        const std::string name = child_atom(field, "name");
        const std::string val = child_atom(field, "value");
        if (name == "Reference" && !val.empty()) eff.reference = val;
        else if (name == "Value") eff.value = val;
        else if (name == "Footprint" && !val.empty()) eff.library_id = val;
    }
    if (const KiCadSExpr* dnp = selected->find("dnp")) {
        if (dnp->size() == 1 || dnp->atom_at(1) == "yes" || dnp->atom_at(1) == "true") eff.dnp = true;
        else if (dnp->atom_at(1) == "no" || dnp->atom_at(1) == "false") eff.dnp = false;
    }
    return eff;
}

// ---------------------------------------------------------------------------
// Component join classification
// ---------------------------------------------------------------------------

std::optional<double> parse_resistor_ohm(const std::string& value, const std::string& ref) {
    const std::string trimmed(trim_ascii(value));
    if (trimmed.empty()) return std::nullopt;
    const std::string low = to_lower_ascii(trimmed);
    if (low == "0" || low == "0.0" || low == "0r" || low == "0r0" || low == "0r00" ||
        low == "0 ohm" || low == "0 ohms" || low == "0ohm" || low == "0ohms" ||
        low == "jumper" || low == "shunt" || low == "short") {
        return 0.0;
    }
    if (const auto parsed = parse_passive_value(trimmed, ref)) {
        if (parsed->role == PartRole::Resistor && parsed->resistance_ohm) return parsed->resistance_ohm;
    }
    // Also handle "<number> ohm" with a space when ref is not R*.
    const std::size_t sp = low.find(' ');
    if (sp != std::string::npos) {
        const std::string_view unit = trim_ascii(std::string_view(low).substr(sp + 1));
        if (unit == "ohm" || unit == "ohms" || unit == "r") {
            const std::string joined = trimmed.substr(0, sp) + "R";
            if (const auto parsed = parse_passive_value(joined, "R1")) {
                if (parsed->role == PartRole::Resistor && parsed->resistance_ohm) return parsed->resistance_ohm;
            }
        }
    }
    return std::nullopt;
}

// Extract explicit DC resistance (e.g., "DCR=0.15R" or "0.2R") from a ferrite/inductor value,
// avoiding AC impedance at frequency such as "600R@100MHz".
std::optional<double> parse_explicit_dcr_ohm(const std::string& value) {
    const std::string low = to_lower_ascii(value);
    const auto try_token = [](std::string_view tok) -> std::optional<double> {
        tok = trim_ascii(tok);
        if (tok.empty()) return std::nullopt;
        const std::string tlow = to_lower_ascii(tok);
        if (tlow.find('@') != std::string::npos || tlow.find("mhz") != std::string::npos ||
            tlow.find("khz") != std::string::npos || tlow.find("ghz") != std::string::npos) {
            return std::nullopt;
        }
        if (const auto parsed = parse_passive_value(tok, "R1")) {
            if (parsed->role == PartRole::Resistor && parsed->resistance_ohm) return parsed->resistance_ohm;
        }
        return std::nullopt;
    };
    const std::size_t dcr_pos = low.find("dcr");
    if (dcr_pos != std::string::npos) {
        std::size_t p = dcr_pos + 3;
        while (p < value.size() && (value[p] == '=' || value[p] == ':' || value[p] == ' ')) ++p;
        std::size_t e = p;
        while (e < value.size() && value[e] != ' ' && value[e] != ',' && value[e] != ';') ++e;
        if (const auto r = try_token(std::string_view(value).substr(p, e - p))) return r;
    }
    // Single bare resistance value without frequency (e.g. "0.1R" or "50mR")
    if (low.find('@') == std::string::npos && low.find("mhz") == std::string::npos &&
        low.find("khz") == std::string::npos) {
        if (const auto r = try_token(value)) return r;
    }
    return std::nullopt;
}

struct PartClassification {
    bool joins = false;
    bool is_candidate_if_fitted = false;
    bool is_net_tie = false;
    bool is_mounting_hole = false;
    GroundJoinType type = GroundJoinType::LowImpedancePart;
    std::string part_kind;  // "net_tie", "resistor", "ferrite", "jumper", "mounting_hole"
    std::optional<double> impedance_ohm;
    std::string shield;
    std::vector<std::vector<std::string>> pad_groups;  // Pad-name groups to link internally.
    bool link_all_pads = false;
};

bool is_capacitor_part(const EffectivePart& eff) {
    const std::string pref = ref_alpha_prefix(eff.reference);
    if (ref_has_prefix_and_digit(eff.reference, "C") || ref_has_prefix_and_digit(eff.reference, "CY") ||
        ref_has_prefix_and_digit(eff.reference, "CX")) {
        return true;
    }
    if (const auto parsed = parse_passive_value(eff.value, eff.reference)) {
        if (parsed->role == PartRole::Capacitor) return true;
    }
    if (pref == "C" && contains_ci(eff.library_id, "capacitor")) return true;
    return false;
}

bool is_net_tie_footprint(const CopperPart& cp, const EffectivePart& eff) {
    if (!cp.net_tie_groups.empty()) return true;
    if (contains_ci(eff.library_id, "nettie") || contains_ci(eff.library_id, "net_tie") ||
        contains_ci(eff.library_id, "net-tie") || contains_ci(eff.value, "nettie") ||
        contains_ci(eff.value, "net_tie") || contains_ci(eff.value, "net-tie")) {
        return true;
    }
    if (ref_has_prefix_and_digit(eff.reference, "NT")) return true;
    if (contains_ci(eff.library_id, "solderjumper") && contains_ci(eff.library_id, "bridged") &&
        !contains_ci(eff.library_id, "open")) {
        return true;
    }
    if (contains_ci(eff.value, "solderjumper") && contains_ci(eff.value, "bridged") &&
        !contains_ci(eff.value, "open")) {
        return true;
    }
    return false;
}

bool is_mounting_hole_footprint(const EffectivePart& eff) {
    if (contains_ci(eff.library_id, "mountinghole") || contains_ci(eff.library_id, "mounting_hole") ||
        contains_ci(eff.library_id, "mounthole") || contains_ci(eff.value, "mountinghole") ||
        contains_ci(eff.value, "mounting_hole")) {
        return true;
    }
    return ref_has_prefix_and_digit(eff.reference, "H") || ref_has_prefix_and_digit(eff.reference, "MH") ||
           ref_has_prefix_and_digit(eff.reference, "MTG");
}

bool is_ferrite_or_inductor(const CopperPart& cp, const EffectivePart& eff) {
    if (cp.pads.size() != 2) return false;
    if (ref_has_prefix_and_digit(eff.reference, "FB") || ref_has_prefix_and_digit(eff.reference, "FL") ||
        ref_has_prefix_and_digit(eff.reference, "L")) {
        return true;
    }
    if (contains_ci(eff.value, "ferrite") || contains_ci(eff.value, "bead") ||
        contains_ci(eff.library_id, "ferrite") || contains_ci(eff.library_id, "bead")) {
        return true;
    }
    return false;
}

bool is_jumper_part(const EffectivePart& eff) {
    return ref_has_prefix_and_digit(eff.reference, "JP") || ref_has_prefix_and_digit(eff.reference, "SJ") ||
           contains_ci(eff.library_id, "jumper") || contains_ci(eff.value, "jumper");
}

PartClassification classify_part(const CopperPart& cp, const EffectivePart& eff,
                                 const GroundJoinPartSpec* declared, double max_ohm,
                                 const std::set<std::string>& ground_set) {
    PartClassification out;
    if (declared != nullptr) {
        const std::string& kind = declared->kind;
        if (kind == "capacitor" || kind == "isolated") return out;
        if (kind == "net_tie") {
            out.is_net_tie = true;
            out.is_candidate_if_fitted = true;
            out.type = GroundJoinType::NetTie;
            out.part_kind = "net_tie";
            out.impedance_ohm = declared->impedance_ohm;
            if (!declared->pairs.empty()) {
                for (const auto& p : declared->pairs) out.pad_groups.push_back({p.first, p.second});
            } else if (!cp.net_tie_groups.empty()) {
                out.pad_groups = cp.net_tie_groups;
            } else {
                out.link_all_pads = true;
            }
            out.joins = !eff.dnp;
            return out;
        }
        if (kind == "mounting_hole") {
            out.is_mounting_hole = true;
            out.is_candidate_if_fitted = true;
            out.type = GroundJoinType::MountingHole;
            out.part_kind = "mounting_hole";
            out.impedance_ohm = declared->impedance_ohm;
            out.shield = declared->shield;
            if (!declared->pairs.empty()) {
                for (const auto& p : declared->pairs) out.pad_groups.push_back({p.first, p.second});
            } else {
                out.link_all_pads = true;
            }
            out.joins = !eff.dnp;
            return out;
        }
        if (kind == "resistor" || kind == "ferrite" || kind == "jumper") {
            out.type = GroundJoinType::LowImpedancePart;
            out.part_kind = kind;
            std::optional<double> imp = declared->impedance_ohm;
            if (!imp) {
                if (kind == "resistor") imp = parse_resistor_ohm(eff.value, eff.reference);
                else if (kind == "ferrite") imp = parse_explicit_dcr_ohm(eff.value);
                else if (kind == "jumper") imp = 0.0;
            }
            out.impedance_ohm = imp;
            bool below = false;
            if (imp) below = (*imp <= max_ohm + 1e-12);
            else if (kind == "ferrite") below = (max_ohm > 0.0);
            out.is_candidate_if_fitted = below;
            if (!declared->pairs.empty()) {
                for (const auto& p : declared->pairs) out.pad_groups.push_back({p.first, p.second});
            } else if (cp.pads.size() == 2) {
                out.link_all_pads = true;
            }
            out.joins = below && !eff.dnp;
            return out;
        }
        return out;
    }

    // Automatic classification (no explicit entry in spec.parts).
    if (is_net_tie_footprint(cp, eff)) {
        out.is_net_tie = true;
        out.is_candidate_if_fitted = true;
        out.type = GroundJoinType::NetTie;
        out.part_kind = "net_tie";
        if (!cp.net_tie_groups.empty()) out.pad_groups = cp.net_tie_groups;
        else out.link_all_pads = true;
        out.joins = !eff.dnp;
        return out;
    }

    if (is_mounting_hole_footprint(eff)) {
        out.is_mounting_hole = true;
        // Count distinct ground nets touching this mounting hole's pads.
        std::set<std::string> touched_gnds;
        for (const auto& pad : cp.footprint->pads) {
            if (ground_set.count(pad.net_name)) touched_gnds.insert(pad.net_name);
        }
        if (touched_gnds.size() >= 2) {
            out.is_candidate_if_fitted = true;
            out.type = GroundJoinType::MountingHole;
            out.part_kind = "mounting_hole";
            out.link_all_pads = true;
            out.joins = !eff.dnp;
        }
        return out;
    }

    // Capacitors must never count as a DC join.
    if (is_capacitor_part(eff)) return out;

    // Resistors (2-pad or resistor with explicit value <= max_ohm).
    if (ref_has_prefix_and_digit(eff.reference, "R") || ref_has_prefix_and_digit(eff.reference, "RN") ||
        ref_has_prefix_and_digit(eff.reference, "RV")) {
        if (cp.pads.size() == 2) {
            if (const auto ohm = parse_resistor_ohm(eff.value, eff.reference)) {
                out.impedance_ohm = ohm;
                if (*ohm <= max_ohm + 1e-12) {
                    out.is_candidate_if_fitted = true;
                    out.type = GroundJoinType::LowImpedancePart;
                    out.part_kind = "resistor";
                    out.link_all_pads = true;
                    out.joins = !eff.dnp;
                }
            }
        }
        return out;
    }

    // Ferrite beads and 2-pin inductors.
    if (is_ferrite_or_inductor(cp, eff)) {
        const auto dcr = parse_explicit_dcr_ohm(eff.value);
        out.impedance_ohm = dcr;
        const bool below = dcr ? (*dcr <= max_ohm + 1e-12) : (max_ohm > 0.0);
        if (below) {
            out.is_candidate_if_fitted = true;
            out.type = GroundJoinType::LowImpedancePart;
            out.part_kind = "ferrite";
            out.link_all_pads = true;
            out.joins = !eff.dnp;
        }
        return out;
    }

    // Jumpers (closed / bridged / 0-ohm).
    if (is_jumper_part(eff)) {
        if (contains_ci(eff.value, "open") || contains_ci(eff.library_id, "open")) return out;
        if (!cp.jumper_groups.empty()) {
            out.is_candidate_if_fitted = true;
            out.type = GroundJoinType::LowImpedancePart;
            out.part_kind = "jumper";
            out.impedance_ohm = 0.0;
            out.pad_groups = cp.jumper_groups;
            out.joins = !eff.dnp;
            return out;
        }
        if (cp.pads.size() == 2) {
            if (const auto ohm = parse_resistor_ohm(eff.value, eff.reference); ohm && *ohm <= max_ohm + 1e-12) {
                out.is_candidate_if_fitted = true;
                out.type = GroundJoinType::LowImpedancePart;
                out.part_kind = "jumper";
                out.impedance_ohm = ohm;
                out.link_all_pads = true;
                out.joins = !eff.dnp;
                return out;
            }
            if (contains_ci(eff.value, "closed") || contains_ci(eff.value, "bridged") ||
                contains_ci(eff.value, "short")) {
                out.is_candidate_if_fitted = true;
                out.type = GroundJoinType::LowImpedancePart;
                out.part_kind = "jumper";
                out.impedance_ohm = 0.0;
                out.link_all_pads = true;
                out.joins = !eff.dnp;
                return out;
            }
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// Signal distance to nearest join
// ---------------------------------------------------------------------------

struct GroundZonePoly {
    std::string net;
    std::string layer;
    std::vector<Vec2> outline;
    std::vector<std::vector<Vec2>> cutouts;
    Box bbox;
};

Vec2 closest_point_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = ab.x * ab.x + ab.y * ab.y;
    if (len2 <= 1e-18) return a;
    const double t = std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2, 0.0, 1.0);
    return {a.x + t * ab.x, a.y + t * ab.y};
}

bool boxes_overlap(const Box& a, const Box& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

std::vector<GroundCrossingSignal> compute_crossing_signals(
    const KiCadPcb& pcb,
    const std::vector<std::string>& ground_nets,
    const std::vector<EffectivePart>& eff_parts,
    const std::vector<DetectedGroundJoin>& joins) {
    const std::set<std::string> ground_set(ground_nets.begin(), ground_nets.end());
    const std::vector<std::string> copper_layers = pcb.copper_layer_names();
    std::map<std::string, std::size_t> layer_index;
    for (std::size_t i = 0; i < copper_layers.size(); ++i) layer_index[copper_layers[i]] = i;

    // 1. Collect ground zone polygons indexed by layer.
    std::map<std::string, std::vector<GroundZonePoly>> zones_by_layer;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || !ground_set.count(z.net_name)) continue;
        if (!z.filled_polygons.empty()) {
            for (const auto& fp : z.filled_polygons) {
                if (fp.pts_um.size() < 3) continue;
                GroundZonePoly zp;
                zp.net = z.net_name;
                zp.layer = fp.layer;
                zp.outline = fp.pts_um;
                for (const auto& pt : zp.outline) zp.bbox.add(pt);
                zones_by_layer[zp.layer].push_back(std::move(zp));
            }
        } else if (z.outline_um.size() >= 3) {
            Box box;
            for (const auto& pt : z.outline_um) box.add(pt);
            for (const auto& layer : z.layers) {
                zones_by_layer[layer].push_back({z.net_name, layer, z.outline_um, z.cutouts_um, box});
            }
        }
    }

    const auto ref_layers_for = [&](const std::string& layer) -> std::vector<std::string> {
        std::vector<std::string> out;
        const auto it = layer_index.find(layer);
        if (it != layer_index.end()) {
            const std::size_t idx = it->second;
            if (idx > 0 && zones_by_layer.count(copper_layers[idx - 1])) out.push_back(copper_layers[idx - 1]);
            if (idx + 1 < copper_layers.size() && zones_by_layer.count(copper_layers[idx + 1]))
                out.push_back(copper_layers[idx + 1]);
        }
        if (out.empty() && zones_by_layer.count(layer)) out.push_back(layer);
        return out;
    };

    // Index all routed segments + arc chords + vias per non-ground signal net.
    struct NetCopper {
        std::vector<KiCadSegment> segments;
        std::vector<Vec2> vias;
    };
    std::map<std::string, NetCopper> signal_copper;
    for (const auto& s : pcb.segments) {
        if (is_unconnected_net(s.net_name) || ground_set.count(s.net_name)) continue;
        signal_copper[s.net_name].segments.push_back(s);
    }
    for (const auto& a : pcb.arcs) {
        if (is_unconnected_net(a.net_name) || ground_set.count(a.net_name)) continue;
        auto chords = a.chords(false);
        auto& dst = signal_copper[a.net_name].segments;
        dst.insert(dst.end(), chords.begin(), chords.end());
    }
    for (const auto& v : pcb.vias) {
        if (is_unconnected_net(v.net_name) || ground_set.count(v.net_name)) continue;
        signal_copper[v.net_name].vias.push_back(v.position_um);
    }

    using Key = std::tuple<std::string, std::string, std::string>;  // (signal_net, net_a, net_b) with net_a < net_b
    struct SignalEvidence {
        std::vector<Vec2> plane_crossings;
        bool has_component_domain = false;
        std::vector<Vec2> pads_a;
        std::vector<Vec2> pads_b;
    };
    std::map<Key, SignalEvidence> evidence;

    // Method 1: Plane/zone split crossings along routed signal segments.
    const auto ground_at_point = [&](const std::vector<std::string>& rlayers, Vec2 pt) -> std::set<std::string> {
        std::set<std::string> hits;
        for (const auto& rl : rlayers) {
            const auto it = zones_by_layer.find(rl);
            if (it == zones_by_layer.end()) continue;
            for (const auto& zp : it->second) {
                if (pt.x < zp.bbox.x0 || pt.x > zp.bbox.x1 || pt.y < zp.bbox.y0 || pt.y > zp.bbox.y1) continue;
                if (point_in_polygon(pt, zp.outline, zp.cutouts)) hits.insert(zp.net);
            }
        }
        return hits;
    };

    for (const auto& [net, copper] : signal_copper) {
        // Quick bbox screen: collect which ground nets overlap any segment bbox of this signal.
        std::set<std::string> candidate_gnds;
        for (const auto& seg : copper.segments) {
            const auto rlayers = ref_layers_for(seg.layer);
            if (rlayers.empty()) continue;
            Box sbox;
            sbox.add(seg.start_um);
            sbox.add(seg.end_um);
            for (const auto& rl : rlayers) {
                for (const auto& zp : zones_by_layer[rl]) {
                    if (boxes_overlap(sbox, zp.bbox)) candidate_gnds.insert(zp.net);
                }
            }
        }
        if (candidate_gnds.size() < 2) continue;

        // Track ground samples per net to catch both intra-segment and cross-segment split crossings.
        std::map<std::string, std::vector<Vec2>> net_gnd_samples;
        std::set<std::pair<std::string, std::string>> direct_crossed;
        for (const auto& seg : copper.segments) {
            const auto rlayers = ref_layers_for(seg.layer);
            if (rlayers.empty()) continue;
            Box sbox;
            sbox.add(seg.start_um);
            sbox.add(seg.end_um);
            std::set<std::string> seg_gnds;
            for (const auto& rl : rlayers) {
                for (const auto& zp : zones_by_layer[rl]) {
                    if (boxes_overlap(sbox, zp.bbox)) seg_gnds.insert(zp.net);
                }
            }
            if (seg_gnds.empty()) continue;
            const double len = seg.length_um();
            const int samples = std::clamp(static_cast<int>(std::ceil(len / 500.0)) + 1, 2, 64);
            std::string prev_gnd;
            Vec2 prev_pt{};
            for (int k = 0; k < samples; ++k) {
                const double t = samples > 1 ? static_cast<double>(k) / static_cast<double>(samples - 1) : 0.0;
                const Vec2 pt = {seg.start_um.x + t * (seg.end_um.x - seg.start_um.x),
                                 seg.start_um.y + t * (seg.end_um.y - seg.start_um.y)};
                const auto hits = ground_at_point(rlayers, pt);
                if (hits.size() == 1) {
                    const std::string& g = *hits.begin();
                    net_gnd_samples[g].push_back(pt);
                    if (!prev_gnd.empty() && prev_gnd != g) {
                        const auto [a, b] = std::minmax(prev_gnd, g);
                        evidence[{net, a, b}].plane_crossings.push_back((prev_pt + pt) * 0.5);
                        direct_crossed.insert({a, b});
                    }
                    prev_gnd = g;
                    prev_pt = pt;
                }
            }
        }
        // Catch multi-segment split crossings where one segment ends in the split gap and the next enters the other plane.
        for (auto it_a = net_gnd_samples.begin(); it_a != net_gnd_samples.end(); ++it_a) {
            for (auto it_b = std::next(it_a); it_b != net_gnd_samples.end(); ++it_b) {
                const std::pair<std::string, std::string> pair_key{it_a->first, it_b->first};
                if (direct_crossed.count(pair_key)) continue;
                double best_d2 = std::numeric_limits<double>::infinity();
                Vec2 best_mid{};
                for (const Vec2& pa : it_a->second) {
                    for (const Vec2& pb : it_b->second) {
                        const Vec2 diff = pb - pa;
                        const double d2 = diff.x * diff.x + diff.y * diff.y;
                        if (d2 < best_d2) {
                            best_d2 = d2;
                            best_mid = (pa + pb) * 0.5;
                        }
                    }
                }
                if (std::isfinite(best_d2)) {
                    evidence[{net, it_a->first, it_b->first}].plane_crossings.push_back(best_mid);
                }
            }
        }
    }

    // Method 2: Component ground domains (signal connects a footprint on g_a to a footprint on g_b).
    std::map<std::string, std::map<std::string, std::vector<Vec2>>> signal_domain_pads;
    for (std::size_t i = 0; i < pcb.footprints.size() && i < eff_parts.size(); ++i) {
        if (eff_parts[i].dnp) continue;
        const auto& fp = pcb.footprints[i];
        std::set<std::string> fp_gnds;
        for (const auto& pad : fp.pads) {
            if (ground_set.count(pad.net_name)) fp_gnds.insert(pad.net_name);
        }
        if (fp_gnds.size() != 1) continue;
        const std::string& domain = *fp_gnds.begin();
        for (const auto& pad : fp.pads) {
            if (is_unconnected_net(pad.net_name) || ground_set.count(pad.net_name)) continue;
            signal_domain_pads[pad.net_name][domain].push_back(pad.position_um);
        }
    }
    for (const auto& [net, dom_map] : signal_domain_pads) {
        if (dom_map.size() < 2) continue;
        for (auto it_a = dom_map.begin(); it_a != dom_map.end(); ++it_a) {
            for (auto it_b = std::next(it_a); it_b != dom_map.end(); ++it_b) {
                auto& ev = evidence[{net, it_a->first, it_b->first}];
                ev.has_component_domain = true;
                ev.pads_a = it_a->second;
                ev.pads_b = it_b->second;
            }
        }
    }

    // Index detected joins by canonical pair (net_a, net_b).
    std::map<std::pair<std::string, std::string>, std::vector<const DetectedGroundJoin*>> joins_by_pair;
    for (const auto& j : joins) {
        const auto [a, b] = std::minmax(j.net_a, j.net_b);
        joins_by_pair[{a, b}].push_back(&j);
    }

    std::vector<GroundCrossingSignal> out;
    for (const auto& [key, ev] : evidence) {
        const auto& [net, net_a, net_b] = key;
        GroundCrossingSignal sig;
        sig.net = net;
        sig.net_a = net_a;
        sig.net_b = net_b;
        const bool has_plane = !ev.plane_crossings.empty();
        if (has_plane && ev.has_component_domain) sig.evidence = "plane_crossing+component_domain";
        else if (has_plane) sig.evidence = "plane_crossing";
        else sig.evidence = "component_domain";

        const auto jit = joins_by_pair.find({net_a, net_b});
        const bool has_joins = jit != joins_by_pair.end() && !jit->second.empty();

        if (has_plane) {
            if (!has_joins) {
                sig.crossing_pos_um = ev.plane_crossings.front();
            } else {
                // Report the crossing point that is farthest from its nearest join (worst return detour).
                double worst_um = -1.0;
                for (const Vec2& cp : ev.plane_crossings) {
                    double best_um = std::numeric_limits<double>::infinity();
                    const DetectedGroundJoin* best_join = nullptr;
                    for (const DetectedGroundJoin* j : jit->second) {
                        const double d = norm(cp - j->position_um);
                        if (d < best_um) {
                            best_um = d;
                            best_join = j;
                        }
                    }
                    if (best_join && best_um > worst_um) {
                        worst_um = best_um;
                        sig.crossing_pos_um = cp;
                        sig.nearest_join_distance_mm = best_um / 1000.0;
                        sig.nearest_join_ref = best_join->ref;
                        sig.nearest_join_pos_um = best_join->position_um;
                    }
                }
            }
        } else {
            // Component-domain signal without a detected zone split crossing: measure closest approach of signal copper.
            const auto cop_it = signal_copper.find(net);
            if (has_joins) {
                double best_um = std::numeric_limits<double>::infinity();
                const DetectedGroundJoin* best_join = nullptr;
                Vec2 best_pt{};
                const auto consider_point = [&](Vec2 pt) {
                    for (const DetectedGroundJoin* j : jit->second) {
                        const double d = norm(pt - j->position_um);
                        if (d < best_um) {
                            best_um = d;
                            best_join = j;
                            best_pt = pt;
                        }
                    }
                };
                if (cop_it != signal_copper.end() && (!cop_it->second.segments.empty() || !cop_it->second.vias.empty())) {
                    for (const auto& seg : cop_it->second.segments) {
                        for (const DetectedGroundJoin* j : jit->second) {
                            const Vec2 pt = closest_point_on_segment(j->position_um, seg.start_um, seg.end_um);
                            const double d = norm(pt - j->position_um);
                            if (d < best_um) {
                                best_um = d;
                                best_join = j;
                                best_pt = pt;
                            }
                        }
                    }
                    for (const Vec2& vp : cop_it->second.vias) consider_point(vp);
                } else {
                    for (const Vec2& pa : ev.pads_a) {
                        for (const Vec2& pb : ev.pads_b) {
                            for (const DetectedGroundJoin* j : jit->second) {
                                const Vec2 pt = closest_point_on_segment(j->position_um, pa, pb);
                                const double d = norm(pt - j->position_um);
                                if (d < best_um) {
                                    best_um = d;
                                    best_join = j;
                                    best_pt = pt;
                                }
                            }
                        }
                    }
                }
                if (best_join) {
                    sig.crossing_pos_um = best_pt;
                    sig.nearest_join_distance_mm = best_um / 1000.0;
                    sig.nearest_join_ref = best_join->ref;
                    sig.nearest_join_pos_um = best_join->position_um;
                }
            } else if (!ev.pads_a.empty() && !ev.pads_b.empty()) {
                double best_d2 = std::numeric_limits<double>::infinity();
                for (const Vec2& pa : ev.pads_a) {
                    for (const Vec2& pb : ev.pads_b) {
                        const Vec2 diff = pb - pa;
                        const double d2 = diff.x * diff.x + diff.y * diff.y;
                        if (d2 < best_d2) {
                            best_d2 = d2;
                            sig.crossing_pos_um = (pa + pb) * 0.5;
                        }
                    }
                }
            }
        }
        out.push_back(std::move(sig));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Formatting helpers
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

std::string json_num(double v, int digits = 4) {
    if (!std::isfinite(v)) return "null";
    std::ostringstream os;
    os.imbue(std::locale::classic());
    const double scale = std::pow(10.0, digits);
    const double rounded = std::round(v * scale) / scale;
    os << std::fixed << std::setprecision(digits) << (rounded == 0.0 ? 0.0 : rounded);
    return os.str();
}

std::string json_mm_from_um(double um) { return json_num(um / 1000.0, 4); }

std::string variant_label(const std::string& variant) { return variant.empty() ? "base" : variant; }

bool join_matches_allowed_kind(const DetectedGroundJoin& join, const std::vector<std::string>& allowed_kinds) {
    if (allowed_kinds.empty()) return true;
    const std::string type_name = ground_join_type_text(join.type);
    for (const auto& k : allowed_kinds) {
        if (k == type_name || (!join.part_kind.empty() && k == join.part_kind)) return true;
    }
    return false;
}

bool join_matches_allowed_part(const DetectedGroundJoin& join, const std::vector<std::string>& allowed_parts) {
    if (allowed_parts.empty()) return true;
    if (join.ref.empty()) return false;
    if (std::find(allowed_parts.begin(), allowed_parts.end(), join.ref) != allowed_parts.end()) return true;
    // Multi-part join (e.g. "H1+H2"): permitted if every constituent ref is in allowed_parts.
    if (join.ref.find('+') != std::string::npos) {
        std::size_t start = 0;
        while (start <= join.ref.size()) {
            const std::size_t plus = join.ref.find('+', start);
            const std::string part = join.ref.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
            if (std::find(allowed_parts.begin(), allowed_parts.end(), part) == allowed_parts.end()) return false;
            if (plus == std::string::npos) break;
            start = plus + 1;
        }
        return true;
    }
    return false;
}

GroundJoinStatus combine_status(const std::vector<GroundJoinStatus>& all, bool has_plan) {
    if (all.empty()) return has_plan ? GroundJoinStatus::Unassessed : GroundJoinStatus::NotApplicable;
    const auto has = [&](GroundJoinStatus s) { return std::find(all.begin(), all.end(), s) != all.end(); };
    if (!has_plan) return has(GroundJoinStatus::Informational) ? GroundJoinStatus::Informational : GroundJoinStatus::NotApplicable;
    if (has(GroundJoinStatus::Fail)) return GroundJoinStatus::Fail;
    if (has(GroundJoinStatus::Unassessed)) return GroundJoinStatus::Unassessed;
    return GroundJoinStatus::Pass;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public enum names
// ---------------------------------------------------------------------------

const char* ground_join_type_text(GroundJoinType type) {
    switch (type) {
        case GroundJoinType::NetTie: return "net_tie";
        case GroundJoinType::LowImpedancePart: return "low_impedance_part";
        case GroundJoinType::MountingHole: return "mounting_hole";
        case GroundJoinType::CopperShort: break;
    }
    return "copper_short";
}

const char* ground_join_status_text(GroundJoinStatus status) {
    switch (status) {
        case GroundJoinStatus::NotApplicable: return "not_applicable";
        case GroundJoinStatus::Informational: return "informational";
        case GroundJoinStatus::Pass: return "pass";
        case GroundJoinStatus::Fail: return "fail";
        case GroundJoinStatus::Unassessed: break;
    }
    return "unassessed";
}

const char* ground_join_finding_kind_name(GroundJoinFindingKind kind) {
    switch (kind) {
        case GroundJoinFindingKind::MissingJoin: return "ground_join.missing";
        case GroundJoinFindingKind::ExtraJoin: return "ground_join.extra";
        case GroundJoinFindingKind::Unassessed: break;
    }
    return "ground_join.unassessed";
}

// ---------------------------------------------------------------------------
// Core audit
// ---------------------------------------------------------------------------

GroundJoinAuditReport audit_ground_joins(const KiCadPcb& pcb, const std::optional<GroundJoinSpec>& spec) {
    GroundJoinAuditReport report;
    report.has_plan = spec.has_value();
    report.max_join_impedance_ohm = spec ? spec->max_join_impedance_ohm : kDefaultMaxGroundJoinImpedanceOhm;

    // 1. Determine ground nets.
    std::set<std::string> ground_set;
    if (spec) {
        for (const auto& n : spec->ground_nets) {
            if (!n.empty()) ground_set.insert(n);
        }
    } else {
        for (const auto& n : pcb.nets) {
            if (is_auto_ground_net(n.name)) ground_set.insert(n.name);
        }
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (is_auto_ground_net(pad.net_name)) ground_set.insert(pad.net_name);
            }
        }
        for (const auto& s : pcb.segments) {
            if (is_auto_ground_net(s.net_name)) ground_set.insert(s.net_name);
        }
        for (const auto& z : pcb.zones) {
            if (!z.is_keepout && is_auto_ground_net(z.net_name)) ground_set.insert(z.net_name);
        }
    }
    report.ground_nets.assign(ground_set.begin(), ground_set.end());
    if (!report.has_plan && report.ground_nets.size() < 2) {
        report.status = GroundJoinStatus::NotApplicable;
        return report;
    }

    // 2. Build item 203 copper contact graph once.
    const CopperGraph graph = detail::build_copper_graph(pcb);

    // Map each ground net to its copper nodes in the graph.
    std::map<std::string, std::vector<int>> ground_nodes;
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        if (ground_set.count(graph.nodes[i].net)) ground_nodes[graph.nodes[i].net].push_back(static_cast<int>(i));
    }

    // Map declared parts by reference.
    std::map<std::string, const GroundJoinPartSpec*> declared_parts;
    if (spec) {
        for (const auto& p : spec->parts) declared_parts[p.ref] = &p;
    }

    // Map permitted joins by canonical pair (net_a < net_b).
    std::map<std::pair<std::string, std::string>, const GroundJoinPermittedSpec*> permitted_by_pair;
    if (spec) {
        for (const auto& pj : spec->permitted_joins) {
            const auto [a, b] = std::minmax(pj.net_a, pj.net_b);
            permitted_by_pair[{a, b}] = &pj;
        }
    }

    // 3. Evaluate each assembly variant (base + all named board variants).
    const std::vector<std::string> variants = collect_board_variants(pcb);
    std::vector<GroundJoinStatus> variant_statuses;

    for (const std::string& variant : variants) {
        GroundJoinVariantReport vrep;
        vrep.variant = variant;
        std::set<std::string> notes_set;

        // Resolve effective part fields in pcb.footprints order (for signal domain check) and graph.parts order.
        std::vector<EffectivePart> eff_by_pcb_fp(pcb.footprints.size());
        for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
            eff_by_pcb_fp[i] = resolve_effective_part(pcb, pcb.footprints[i], variant);
        }
        std::vector<EffectivePart> eff_by_part(graph.parts.size());
        std::vector<PartClassification> part_class(graph.parts.size());
        std::map<std::string, std::vector<int>> ref_to_parts;

        for (std::size_t i = 0; i < graph.parts.size(); ++i) {
            eff_by_part[i] = resolve_effective_part(pcb, *graph.parts[i].footprint, variant);
            ref_to_parts[eff_by_part[i].reference].push_back(static_cast<int>(i));
        }

        // Assign shield hub node IDs beyond graph.size() for declared mounting holes sharing a shield name.
        std::map<std::string, int> shield_hubs;
        std::size_t next_hub_id = graph.size();

        for (std::size_t i = 0; i < graph.parts.size(); ++i) {
            const auto& cp = graph.parts[i];
            const auto& eff = eff_by_part[i];
            const auto dit = declared_parts.find(eff.reference);
            const GroundJoinPartSpec* decl = dit != declared_parts.end() ? dit->second : nullptr;
            part_class[i] = classify_part(cp, eff, decl, report.max_join_impedance_ohm, ground_set);
            if (eff.dnp && part_class[i].is_candidate_if_fitted) {
                notes_set.insert(eff.reference + " is not fitted in variant '" + variant_label(variant) +
                                 "' and does not join ground nets.");
            }
            if (part_class[i].joins && !part_class[i].shield.empty()) {
                if (!shield_hubs.count(part_class[i].shield)) {
                    shield_hubs[part_class[i].shield] = static_cast<int>(next_hub_id++);
                }
            }
        }

        // Build base internal join links for this variant.
        CopperLinks base_links(next_hub_id);
        for (std::size_t i = 0; i < graph.parts.size(); ++i) {
            const auto& pc = part_class[i];
            if (!pc.joins) continue;
            const auto& cp = graph.parts[i];
            const int pidx = static_cast<int>(i);
            const auto link_nodes = [&](std::vector<int> nodes) {
                std::sort(nodes.begin(), nodes.end());
                nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
                for (std::size_t a = 0; a < nodes.size(); ++a) {
                    for (std::size_t b = a + 1; b < nodes.size(); ++b) {
                        detail::add_copper_link(base_links, nodes[a], nodes[b], true, pidx);
                    }
                }
            };
            if (!pc.pad_groups.empty()) {
                for (const auto& group : pc.pad_groups) {
                    std::vector<int> group_nodes;
                    for (const auto& pad_num : group) {
                        if (const auto pit = cp.pads.find(pad_num); pit != cp.pads.end()) {
                            group_nodes.insert(group_nodes.end(), pit->second.begin(), pit->second.end());
                        }
                    }
                    link_nodes(group_nodes);
                }
            } else if (pc.link_all_pads) {
                link_nodes(cp.nodes);
            }
            if (!pc.shield.empty()) {
                const int hub_id = shield_hubs.at(pc.shield);
                for (const int n : cp.nodes) {
                    detail::add_copper_link(base_links, n, hub_id, true, pidx);
                }
            }
        }

        // Record missing declared ground nets in plan mode.
        std::set<std::string> missing_ground_nets;
        if (report.has_plan) {
            for (const auto& g : report.ground_nets) {
                if (ground_nodes[g].empty()) {
                    missing_ground_nets.insert(g);
                    GroundJoinFinding f;
                    f.kind = GroundJoinFindingKind::Unassessed;
                    f.variant = variant;
                    f.net_a = g;
                    f.reason = "Ground net '" + g + "' has no copper on the board.";
                    vrep.findings.push_back(std::move(f));
                }
            }
            for (const auto& [ref, decl] : declared_parts) {
                const auto it = ref_to_parts.find(ref);
                if (it == ref_to_parts.end()) {
                    notes_set.insert("The board has no part " + ref + ".");
                } else if (it->second.size() > 1) {
                    GroundJoinFinding f;
                    f.kind = GroundJoinFindingKind::Unassessed;
                    f.variant = variant;
                    f.ref = ref;
                    f.reason = "More than one part on the board has the reference " + ref + ".";
                    vrep.findings.push_back(std::move(f));
                }
            }
        }

        // Precompute graphic nodes per part reference (so blocking a net tie blocks its fp_poly bridge too).
        std::map<std::string, std::vector<int>> part_graphic_nodes;
        for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
            if (graph.nodes[i].type == CopperObjectType::Graphic && !graph.nodes[i].ref.empty()) {
                part_graphic_nodes[graph.nodes[i].ref].push_back(static_cast<int>(i));
            }
        }

        // Search every canonical pair (g_a < g_b) of ground nets.
        for (std::size_t ia = 0; ia < report.ground_nets.size(); ++ia) {
            for (std::size_t ib = ia + 1; ib < report.ground_nets.size(); ++ib) {
                const std::string& g_a = report.ground_nets[ia];
                const std::string& g_b = report.ground_nets[ib];
                if (missing_ground_nets.count(g_a) || missing_ground_nets.count(g_b)) continue;

                const auto& nodes_a = ground_nodes[g_a];
                const auto& nodes_b = ground_nodes[g_b];
                if (nodes_a.empty() || nodes_b.empty()) continue;

                // Copy links and prepare node/contact block state for iterative path search.
                CopperLinks active_links = base_links;
                std::vector<bool> blocked_nodes(next_hub_id, false);
                std::set<std::pair<int, int>> blocked_contacts;

                // Block nodes belonging to any third ground net so we only find direct joins between g_a and g_b.
                for (std::size_t ic = 0; ic < report.ground_nets.size(); ++ic) {
                    if (ic == ia || ic == ib) continue;
                    for (const int n : ground_nodes[report.ground_nets[ic]]) {
                        blocked_nodes[static_cast<std::size_t>(n)] = true;
                    }
                }

                std::vector<DetectedGroundJoin> pair_joins;
                for (std::size_t iter = 0; iter < kMaxJoinsPerPair; ++iter) {
                    const auto reach = detail::search_copper_graph(graph, active_links, nodes_a,
                                                                   &blocked_nodes, &blocked_contacts);
                    int best = -1;
                    for (const int nb : nodes_b) {
                        const auto& r = reach[static_cast<std::size_t>(nb)];
                        if (r.possible < 0) continue;
                        if (best < 0 ||
                            std::tie(r.possible, r.hops, nb) <
                                std::tie(reach[static_cast<std::size_t>(best)].possible,
                                         reach[static_cast<std::size_t>(best)].hops, best)) {
                            best = nb;
                        }
                    }
                    if (best < 0) break;

                    // Walk the winning path back to identify bridging parts or copper contacts.
                    std::vector<int> path_nodes;
                    std::set<int> used_parts;
                    std::set<int> used_shield_hubs;
                    std::vector<std::pair<int, int>> contact_edges;
                    for (int at = best; at >= 0;) {
                        path_nodes.push_back(at);
                        const auto& r = reach[static_cast<std::size_t>(at)];
                        if (r.previous < 0) break;
                        if (at >= static_cast<int>(graph.size())) used_shield_hubs.insert(at);
                        if (r.previous >= static_cast<int>(graph.size())) used_shield_hubs.insert(r.previous);
                        if (r.edge.part >= 0) {
                            used_parts.insert(r.edge.part);
                        } else if (!graph.is_hub(at) && !graph.is_hub(r.previous)) {
                            contact_edges.emplace_back(r.previous, at);
                            const auto& na = graph.nodes[static_cast<std::size_t>(r.previous)];
                            const auto& nb = graph.nodes[static_cast<std::size_t>(at)];
                            // Detect copper bridge inside a net tie or mounting hole footprint.
                            for (const auto* n : {&na, &nb}) {
                                if (n->type == CopperObjectType::Graphic && !n->ref.empty()) {
                                    if (const auto pit = ref_to_parts.find(n->ref); pit != ref_to_parts.end()) {
                                        for (const int pi : pit->second) {
                                            if (part_class[static_cast<std::size_t>(pi)].is_net_tie ||
                                                part_class[static_cast<std::size_t>(pi)].is_mounting_hole) {
                                                used_parts.insert(pi);
                                            }
                                        }
                                    }
                                }
                            }
                            if (na.part >= 0 && na.part == nb.part &&
                                (part_class[static_cast<std::size_t>(na.part)].is_net_tie ||
                                 part_class[static_cast<std::size_t>(na.part)].is_mounting_hole)) {
                                used_parts.insert(na.part);
                            }
                        }
                        at = r.previous;
                    }
                    std::reverse(path_nodes.begin(), path_nodes.end());
                    std::reverse(contact_edges.begin(), contact_edges.end());

                    DetectedGroundJoin join;
                    join.net_a = g_a;
                    join.net_b = g_b;
                    join.certain = (reach[static_cast<std::size_t>(best)].possible == 0);
                    join.path = detail::read_copper_path(graph, reach, best);
                    join.path_text = format_protection_path(join.path);

                    bool blocked_anything = false;
                    if (!used_parts.empty()) {
                        std::vector<int> sorted_parts(used_parts.begin(), used_parts.end());
                        std::sort(sorted_parts.begin(), sorted_parts.end(), [&](int a, int b) {
                            return eff_by_part[static_cast<std::size_t>(a)].reference <
                                   eff_by_part[static_cast<std::size_t>(b)].reference;
                        });

                        bool any_mh = !used_shield_hubs.empty();
                        bool any_nt = false;
                        double sum_ohm = 0.0;
                        bool all_have_ohm = true;
                        Vec2 pos_sum{};
                        std::set<std::string> layers_used;

                        for (std::size_t k = 0; k < sorted_parts.size(); ++k) {
                            const int pi = sorted_parts[k];
                            const auto& pc = part_class[static_cast<std::size_t>(pi)];
                            const auto& eff = eff_by_part[static_cast<std::size_t>(pi)];
                            const auto* fp = graph.parts[static_cast<std::size_t>(pi)].footprint;
                            if (k > 0) join.ref += "+";
                            join.ref += eff.reference;
                            if (k == 0) join.value = eff.value;
                            if (pc.is_mounting_hole) any_mh = true;
                            if (pc.is_net_tie) any_nt = true;
                            if (pc.impedance_ohm) sum_ohm += *pc.impedance_ohm;
                            else all_have_ohm = false;
                            pos_sum = pos_sum + fp->position_um;
                            if (!fp->layer.empty()) layers_used.insert(fp->layer);
                        }
                        if (any_mh) {
                            join.type = GroundJoinType::MountingHole;
                            join.part_kind = "mounting_hole";
                        } else if (any_nt) {
                            join.type = GroundJoinType::NetTie;
                            join.part_kind = "net_tie";
                        } else {
                            join.type = GroundJoinType::LowImpedancePart;
                            join.part_kind = sorted_parts.size() == 1
                                                 ? part_class[static_cast<std::size_t>(sorted_parts[0])].part_kind
                                                 : "low_impedance_part";
                        }
                        if (all_have_ohm && !sorted_parts.empty()) join.impedance_ohm = sum_ohm;
                        join.position_um = pos_sum * (1.0 / static_cast<double>(sorted_parts.size()));
                        for (const auto& l : layers_used) join.layer += (join.layer.empty() ? "" : ",") + l;

                        // Block every used part so the next iteration finds independent joins.
                        for (const int pi : sorted_parts) {
                            const auto& cp = graph.parts[static_cast<std::size_t>(pi)];
                            // Remove all active_links belonging to part pi.
                            for (auto& adj : active_links) {
                                const std::size_t before = adj.size();
                                adj.erase(std::remove_if(adj.begin(), adj.end(),
                                                         [pi](const CopperEdge& e) { return e.part == pi; }),
                                          adj.end());
                                if (adj.size() != before) blocked_anything = true;
                            }
                            // Block graphic copper owned by this part (e.g. net-tie fp_poly bridge).
                            const std::string& raw_ref = cp.footprint->reference;
                            if (const auto git = part_graphic_nodes.find(raw_ref); git != part_graphic_nodes.end()) {
                                for (const int gn : git->second) {
                                    if (!blocked_nodes[static_cast<std::size_t>(gn)]) {
                                        blocked_nodes[static_cast<std::size_t>(gn)] = true;
                                        blocked_anything = true;
                                    }
                                }
                            }
                            // Block direct pad-to-pad contacts within this part.
                            for (const int na : cp.nodes) {
                                for (const auto& e : graph.contacts[static_cast<std::size_t>(na)]) {
                                    if (!graph.is_hub(e.to) &&
                                        graph.nodes[static_cast<std::size_t>(e.to)].part == pi) {
                                        if (blocked_contacts.insert(std::minmax(na, e.to)).second)
                                            blocked_anything = true;
                                    }
                                }
                            }
                        }
                    } else {
                        // Direct physical copper short.
                        join.type = GroundJoinType::CopperShort;
                        join.part_kind = "copper_short";
                        // Locate the cross-net contact edge along the path.
                        std::pair<int, int> bridge{-1, -1};
                        for (const auto& [u, v] : contact_edges) {
                            const auto& nu = graph.nodes[static_cast<std::size_t>(u)];
                            const auto& nv = graph.nodes[static_cast<std::size_t>(v)];
                            if (nu.net != nv.net) {
                                bridge = {u, v};
                                break;
                            }
                        }
                        if (bridge.first < 0 && !contact_edges.empty()) bridge = contact_edges.front();
                        if (bridge.first >= 0) {
                            const auto& nu = graph.nodes[static_cast<std::size_t>(bridge.first)];
                            const auto& nv = graph.nodes[static_cast<std::size_t>(bridge.second)];
                            join.position_um = (nu.pos + nv.pos) * 0.5;
                            const CopperLayerMask shared = nu.layers & nv.layers;
                            join.layer = detail::copper_layer_text(graph, shared ? shared : nu.layers);
                            if (blocked_contacts.insert(std::minmax(bridge.first, bridge.second)).second)
                                blocked_anything = true;
                            // If a netless graphic bridged the two nets, block it too.
                            for (const int id : path_nodes) {
                                if (!graph.is_hub(id) &&
                                    graph.nodes[static_cast<std::size_t>(id)].type == CopperObjectType::Graphic &&
                                    graph.nodes[static_cast<std::size_t>(id)].net.empty()) {
                                    if (!blocked_nodes[static_cast<std::size_t>(id)]) {
                                        blocked_nodes[static_cast<std::size_t>(id)] = true;
                                        blocked_anything = true;
                                    }
                                }
                            }
                        }
                    }

                    pair_joins.push_back(std::move(join));
                    if (!blocked_anything) break;
                }

                // Canonical sort of detected joins for this pair.
                std::stable_sort(pair_joins.begin(), pair_joins.end(),
                                 [](const DetectedGroundJoin& a, const DetectedGroundJoin& b) {
                                     const auto nm = [](double um) { return std::llround(um * 1000.0); };
                                     return std::tuple(a.ref, static_cast<int>(a.type), nm(a.position_um.x),
                                                       nm(a.position_um.y), a.path_text) <
                                            std::tuple(b.ref, static_cast<int>(b.type), nm(b.position_um.x),
                                                       nm(b.position_um.y), b.path_text);
                                 });

                // Evaluate against plan specification when present.
                if (report.has_plan) {
                    const auto pit = permitted_by_pair.find({g_a, g_b});
                    const GroundJoinPermittedSpec* pspec = pit != permitted_by_pair.end() ? pit->second : nullptr;
                    const int expected = pspec ? pspec->expected_count : 0;

                    std::vector<std::size_t> permitted_certain_indices;
                    int total_certain = 0;
                    for (std::size_t ji = 0; ji < pair_joins.size(); ++ji) {
                        auto& j = pair_joins[ji];
                        if (!j.certain) {
                            j.permitted = false;
                            GroundJoinFinding f;
                            f.kind = GroundJoinFindingKind::Unassessed;
                            f.variant = variant;
                            f.net_a = g_a;
                            f.net_b = g_b;
                            f.ref = j.ref;
                            f.position_um = j.position_um;
                            f.layer = j.layer;
                            f.expected_count = expected;
                            f.actual_count = static_cast<int>(pair_joins.size());
                            f.path_text = j.path_text;
                            f.reason = "A possible join between " + g_a + " and " + g_b +
                                       " lacks complete copper or zone fill data.";
                            vrep.findings.push_back(std::move(f));
                            continue;
                        }
                        ++total_certain;
                        const bool allowed = pspec != nullptr && expected > 0 &&
                                             join_matches_allowed_part(j, pspec->allowed_parts) &&
                                             join_matches_allowed_kind(j, pspec->allowed_kinds);
                        j.permitted = allowed;
                        if (allowed) {
                            permitted_certain_indices.push_back(ji);
                        } else {
                            GroundJoinFinding f;
                            f.kind = GroundJoinFindingKind::ExtraJoin;
                            f.variant = variant;
                            f.net_a = g_a;
                            f.net_b = g_b;
                            f.ref = j.ref;
                            f.position_um = j.position_um;
                            f.layer = j.layer;
                            f.expected_count = expected;
                            f.actual_count = total_certain;
                            f.path_text = j.path_text;
                            const std::string desc = j.ref.empty()
                                                         ? std::string("copper short")
                                                         : j.ref + " (" + j.part_kind + ")";
                            if (expected == 0) {
                                f.reason = "Unexpected join " + desc + " between " + g_a + " and " + g_b +
                                           " (expected 0 joins).";
                            } else {
                                f.reason = "Unpermitted join " + desc + " between " + g_a + " and " + g_b + ".";
                            }
                            vrep.findings.push_back(std::move(f));
                        }
                    }

                    const int permitted_count = static_cast<int>(permitted_certain_indices.size());
                    if (permitted_count < expected) {
                        GroundJoinFinding f;
                        f.kind = GroundJoinFindingKind::MissingJoin;
                        f.variant = variant;
                        f.net_a = g_a;
                        f.net_b = g_b;
                        f.expected_count = expected;
                        f.actual_count = permitted_count;
                        f.reason = "Expected " + std::to_string(expected) + " permitted join" +
                                   (expected == 1 ? "" : "s") + " between " + g_a + " and " + g_b +
                                   ", found " + std::to_string(permitted_count) + ".";
                        vrep.findings.push_back(std::move(f));
                    } else if (permitted_count > expected) {
                        for (int k = expected; k < permitted_count; ++k) {
                            const auto& j = pair_joins[permitted_certain_indices[static_cast<std::size_t>(k)]];
                            GroundJoinFinding f;
                            f.kind = GroundJoinFindingKind::ExtraJoin;
                            f.variant = variant;
                            f.net_a = g_a;
                            f.net_b = g_b;
                            f.ref = j.ref;
                            f.position_um = j.position_um;
                            f.layer = j.layer;
                            f.expected_count = expected;
                            f.actual_count = permitted_count;
                            f.path_text = j.path_text;
                            const std::string desc = j.ref.empty()
                                                         ? std::string("copper short")
                                                         : j.ref + " (" + j.part_kind + ")";
                            f.reason = "Extra join " + desc + " between " + g_a + " and " + g_b +
                                       ": expected " + std::to_string(expected) + ", found " +
                                       std::to_string(permitted_count) + ".";
                            vrep.findings.push_back(std::move(f));
                        }
                    }
                }

                vrep.joins.insert(vrep.joins.end(), std::make_move_iterator(pair_joins.begin()),
                                  std::make_move_iterator(pair_joins.end()));
            }
        }

        // 4. Signal distances to nearest join in this variant.
        vrep.signals = compute_crossing_signals(pcb, report.ground_nets, eff_by_pcb_fp, vrep.joins);
        vrep.notes.assign(notes_set.begin(), notes_set.end());

        // Determine variant status.
        if (!report.has_plan) {
            vrep.status = GroundJoinStatus::Informational;
        } else {
            bool any_fail = false;
            bool any_unassessed = false;
            for (const auto& f : vrep.findings) {
                if (f.kind == GroundJoinFindingKind::MissingJoin || f.kind == GroundJoinFindingKind::ExtraJoin)
                    any_fail = true;
                else if (f.kind == GroundJoinFindingKind::Unassessed)
                    any_unassessed = true;
            }
            if (any_fail) vrep.status = GroundJoinStatus::Fail;
            else if (any_unassessed) vrep.status = GroundJoinStatus::Unassessed;
            else vrep.status = GroundJoinStatus::Pass;
        }
        variant_statuses.push_back(vrep.status);
        report.variants.push_back(std::move(vrep));
    }

    report.status = combine_status(variant_statuses, report.has_plan);
    return report;
}

std::size_t count_ground_join_findings(const GroundJoinAuditReport& report, GroundJoinFindingKind kind) {
    std::size_t n = 0;
    for (const auto& v : report.variants) {
        for (const auto& f : v.findings) {
            if (f.kind == kind) ++n;
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// JSON and HTML formatting
// ---------------------------------------------------------------------------

std::string format_ground_joins_json(const GroundJoinAuditReport& report) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\"has_plan\":" << (report.has_plan ? "true" : "false")
       << ",\"max_join_impedance_ohm\":" << json_num(report.max_join_impedance_ohm, 4)
       << ",\"status\":" << json_escape(ground_join_status_text(report.status))
       << ",\"ground_nets\":[";
    for (std::size_t i = 0; i < report.ground_nets.size(); ++i) {
        if (i) os << ',';
        os << json_escape(report.ground_nets[i]);
    }
    os << "],\"variants\":[";
    for (std::size_t vi = 0; vi < report.variants.size(); ++vi) {
        if (vi) os << ',';
        const auto& v = report.variants[vi];
        os << "{\"variant\":" << json_escape(variant_label(v.variant))
           << ",\"status\":" << json_escape(ground_join_status_text(v.status))
           << ",\"joins\":[";
        for (std::size_t ji = 0; ji < v.joins.size(); ++ji) {
            if (ji) os << ',';
            const auto& j = v.joins[ji];
            os << "{\"net_a\":" << json_escape(j.net_a)
               << ",\"net_b\":" << json_escape(j.net_b)
               << ",\"type\":" << json_escape(ground_join_type_text(j.type))
               << ",\"part_kind\":" << json_escape(j.part_kind)
               << ",\"ref\":" << json_escape(j.ref)
               << ",\"value\":" << json_escape(j.value)
               << ",\"impedance_ohm\":" << (j.impedance_ohm ? json_num(*j.impedance_ohm, 4) : "null")
               << ",\"layer\":" << json_escape(j.layer)
               << ",\"x_mm\":" << json_mm_from_um(j.position_um.x)
               << ",\"y_mm\":" << json_mm_from_um(j.position_um.y)
               << ",\"certain\":" << (j.certain ? "true" : "false")
               << ",\"permitted\":" << (j.permitted ? "true" : "false")
               << ",\"path_text\":" << json_escape(j.path_text)
               << '}';
        }
        os << "],\"findings\":[";
        for (std::size_t fi = 0; fi < v.findings.size(); ++fi) {
            if (fi) os << ',';
            const auto& f = v.findings[fi];
            os << "{\"code\":" << json_escape(ground_join_finding_kind_name(f.kind))
               << ",\"variant\":" << json_escape(variant_label(f.variant))
               << ",\"net_a\":" << json_escape(f.net_a)
               << ",\"net_b\":" << json_escape(f.net_b)
               << ",\"ref\":" << json_escape(f.ref)
               << ",\"layer\":" << json_escape(f.layer)
               << ",\"x_mm\":" << (f.position_um ? json_mm_from_um(f.position_um->x) : "null")
               << ",\"y_mm\":" << (f.position_um ? json_mm_from_um(f.position_um->y) : "null")
               << ",\"expected_count\":" << f.expected_count
               << ",\"actual_count\":" << f.actual_count
               << ",\"reason\":" << json_escape(f.reason)
               << ",\"path_text\":" << json_escape(f.path_text)
               << '}';
        }
        os << "],\"signals\":[";
        for (std::size_t si = 0; si < v.signals.size(); ++si) {
            if (si) os << ',';
            const auto& s = v.signals[si];
            os << "{\"net\":" << json_escape(s.net)
               << ",\"net_a\":" << json_escape(s.net_a)
               << ",\"net_b\":" << json_escape(s.net_b)
               << ",\"evidence\":" << json_escape(s.evidence)
               << ",\"x_mm\":" << json_mm_from_um(s.crossing_pos_um.x)
               << ",\"y_mm\":" << json_mm_from_um(s.crossing_pos_um.y)
               << ",\"nearest_join_distance_mm\":"
               << (s.nearest_join_distance_mm ? json_num(*s.nearest_join_distance_mm, 4) : "null")
               << ",\"nearest_join_ref\":" << json_escape(s.nearest_join_ref)
               << ",\"nearest_join_x_mm\":" << (s.nearest_join_pos_um ? json_mm_from_um(s.nearest_join_pos_um->x) : "null")
               << ",\"nearest_join_y_mm\":" << (s.nearest_join_pos_um ? json_mm_from_um(s.nearest_join_pos_um->y) : "null")
               << '}';
        }
        os << "],\"notes\":[";
        for (std::size_t ni = 0; ni < v.notes.size(); ++ni) {
            if (ni) os << ',';
            os << json_escape(v.notes[ni]);
        }
        os << "]}";
    }
    os << "]}";
    return os.str();
}

std::string render_ground_joins_html(const GroundJoinAuditReport& report) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "<p>Status: <code>" << html_escape(ground_join_status_text(report.status)) << "</code>";
    if (!report.has_plan) {
        os << " (no plan specification: lists detected joins with no pass/fail verdict)";
    }
    os << " &middot; Maximum join impedance: " << json_num(report.max_join_impedance_ohm, 3)
       << " &Omega; &middot; Ground nets: ";
    for (std::size_t i = 0; i < report.ground_nets.size(); ++i) {
        if (i) os << ", ";
        os << "<code>" << html_escape(report.ground_nets[i]) << "</code>";
    }
    os << ".</p>\n";

    for (const auto& v : report.variants) {
        os << "<h3>Assembly variant <code>" << html_escape(variant_label(v.variant)) << "</code> &mdash; "
           << html_escape(ground_join_status_text(v.status)) << "</h3>\n";
        for (const auto& note : v.notes) os << "<p>" << html_escape(note) << "</p>\n";

        if (!v.joins.empty()) {
            os << "<h4>Detected joins</h4>\n"
               << "<table><thead><tr><th>Nets</th><th>Part</th><th>Kind</th><th>Impedance (&Omega;)</th>"
               << "<th>Position (mm)</th><th>Layer</th><th>Permitted</th><th>Path</th></tr></thead><tbody>\n";
            for (const auto& j : v.joins) {
                os << "<tr><td><code>" << html_escape(j.net_a) << "</code> &harr; <code>"
                   << html_escape(j.net_b) << "</code></td><td><code>"
                   << html_escape(j.ref.empty() ? "(copper)" : j.ref) << "</code></td><td>"
                   << html_escape(j.part_kind) << "</td><td>"
                   << (j.impedance_ohm ? json_num(*j.impedance_ohm, 3) : "&mdash;") << "</td><td>"
                   << json_mm_from_um(j.position_um.x) << ", " << json_mm_from_um(j.position_um.y) << "</td><td>"
                   << html_escape(j.layer) << "</td><td>" << (j.permitted ? "yes" : "no") << "</td><td>"
                   << html_escape(j.path_text) << "</td></tr>\n";
            }
            os << "</tbody></table>\n";
        } else {
            os << "<p>No joins detected between separate ground nets in this variant.</p>\n";
        }

        if (!v.findings.empty()) {
            os << "<h4>Findings</h4>\n"
               << "<table><thead><tr><th>Code</th><th>Nets</th><th>Part</th><th>Position (mm)</th>"
               << "<th>Expected</th><th>Actual</th><th>Reason</th></tr></thead><tbody>\n";
            for (const auto& f : v.findings) {
                os << "<tr><td><code>" << html_escape(ground_join_finding_kind_name(f.kind)) << "</code></td><td><code>"
                   << html_escape(f.net_a) << "</code>"
                   << (f.net_b.empty() ? "" : " &harr; <code>" + html_escape(f.net_b) + "</code>")
                   << "</td><td><code>" << html_escape(f.ref) << "</code></td><td>"
                   << (f.position_um ? json_mm_from_um(f.position_um->x) + ", " + json_mm_from_um(f.position_um->y)
                                     : std::string("&mdash;"))
                   << "</td><td>" << f.expected_count << "</td><td>" << f.actual_count << "</td><td>"
                   << html_escape(f.reason) << "</td></tr>\n";
            }
            os << "</tbody></table>\n";
        }

        if (!v.signals.empty()) {
            os << "<h4>Signals between ground nets</h4>\n"
               << "<table><thead><tr><th>Signal</th><th>Ground nets</th><th>Evidence</th>"
               << "<th>Position (mm)</th><th>Nearest join</th><th>Distance (mm)</th></tr></thead><tbody>\n";
            for (const auto& s : v.signals) {
                os << "<tr><td><code>" << html_escape(s.net) << "</code></td><td><code>"
                   << html_escape(s.net_a) << "</code> &harr; <code>" << html_escape(s.net_b)
                   << "</code></td><td>" << html_escape(s.evidence) << "</td><td>"
                   << json_mm_from_um(s.crossing_pos_um.x) << ", " << json_mm_from_um(s.crossing_pos_um.y)
                   << "</td><td><code>"
                   << html_escape(s.nearest_join_ref.empty() ? (s.nearest_join_distance_mm ? "(copper)" : "none")
                                                             : s.nearest_join_ref)
                   << "</code></td><td>"
                   << (s.nearest_join_distance_mm ? json_num(*s.nearest_join_distance_mm, 3) : std::string("none"))
                   << "</td></tr>\n";
            }
            os << "</tbody></table>\n";
        }
    }
    return os.str();
}

}  // namespace kr
