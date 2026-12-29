// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_profile_audit.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "board_shapes.hpp"
#include "kr/board_audit.hpp"
#include "kr/copperhead_parity.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

namespace kr {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }
    return out;
}

}  // namespace

const char* fab_hole_class_name(FabHoleClass kind) {
    switch (kind) {
        case FabHoleClass::Pth: return "pth";
        case FabHoleClass::Via: return "via";
        case FabHoleClass::Npth: return "npth";
    }
    return "pth";
}

const char* fab_finding_code_name(FabFindingCode code) {
    switch (code) {
        case FabFindingCode::BelowMinPlatedSlotLengthRatio: return "below_min_plated_slot_length_ratio";
        case FabFindingCode::BelowMinPlatedSlotWidth: return "below_min_plated_slot_width";
        case FabFindingCode::BelowMinPthAnnularRing: return "below_min_pth_annular_ring";
        case FabFindingCode::BelowMinSurfacePadWidth: return "below_min_surface_pad_width";
        case FabFindingCode::BelowMinTrackWidth: return "below_min_track_width";
        case FabFindingCode::BelowMinViaAnnularRing: return "below_min_via_annular_ring";
        case FabFindingCode::BelowMinViaDrill: return "below_min_via_drill";
        case FabFindingCode::BelowMinViaPad: return "below_min_via_pad";
        case FabFindingCode::CopperTouching: return "copper_touching";
        case FabFindingCode::CopperSpacingViolation: return "copper_spacing_violation";
        case FabFindingCode::CopperToBoardEdge: return "copper_to_board_edge";
        case FabFindingCode::FilledCappedViaRequired: return "filled_capped_via_required";
        case FabFindingCode::FragileSliverConnection: return "fragile_sliver_connection";
        case FabFindingCode::NpthToCopper: return "npth_to_copper";
        case FabFindingCode::PthToCopperInner: return "pth_to_copper_inner";
        case FabFindingCode::PthToCopperOuter: return "pth_to_copper_outer";
        case FabFindingCode::PthToHole: return "pth_to_hole";
        case FabFindingCode::SmallViaSurcharge: return "small_via_surcharge";
        case FabFindingCode::ViaToCopper: return "via_to_copper";
        case FabFindingCode::ViaToVia: return "via_to_via";
    }
    return "below_min_pth_annular_ring";
}

namespace {

struct FabLimits {
    const char* id;
    const char* date;
    const char* description;
    double track, spacing;
    double pth_to_copper_outer, pth_to_copper_inner, npth_to_copper, pth_to_hole, via_to_via, via_to_copper;
    double via_drill, via_pad, pth_ring;
    double surcharge_drill, surcharge_mid_drill, surcharge_mid_pad;
    std::optional<double> via_ring, routed_edge, vcut_edge;  // empty: the supplier gives no value
    int outer_copper_oz = 1;
    std::optional<double> plated_slot_width, plated_slot_ratio;  // empty: missing or conflicting
};

// The only table with the limits of the built-in profiles (um).
//
// Source of the jlcpcb_* and 2026-standard-* rows: https://jlcpcb.com/capabilities/pcb-capabilities, read on
// 2026-12-23. The page shows no date. Each value is a minimum for a rigid FR-4 board with 1 oz copper:
//   track, spacing        0.10 mm on 1 and 2 layers, 0.09 mm on more layers (3 mil only in a BGA fan-out)
//   PTH to copper         "PTH to Track" 0.28 mm (0.35 mm recommended). Inner layer PTH pad hole to copper 0.3 mm
//   NPTH to copper        "NPTH to Track" 0.2 mm
//   PTH to hole           "Pad Hole-to-Hole Spacing" 0.45 mm
//   via to via            "Via Hole-to-Hole Spacing" 0.2 mm
//   via to copper         "Via hole to Track" and "Inner layer via hole to copper clearance" 0.2 mm
//   via drill, via pad    0.15 mm and 0.25 mm on 2 or more layers. The page gives 0.1 mm and 0.2 mm only for a board of
//                         1 mm or less with an ENIG or OSP finish, so the table does not use them
//   PTH ring              0.18 mm on 2 layers (0.25 mm recommended), 0.15 mm on more layers (0.20 mm recommended).
//                         The page gives no ring limit for 1 layer, and it gives a minimum drill of 0.3 mm there
//   extra cost            a via drill of 0.1 or 0.15 mm, or a drill of 0.2 or 0.25 mm with a pad below 0.45 mm. The page
//                         on extra charges (updated 2026-11-10) calls holes of 0.3 mm or more standard. It gives no
//                         drill and pad price table. The ranges in check_small_via_surcharge are estimates.
//   via ring              "Via diameter should be 0.1mm (0.15mm preferred) larger than Via hole size", thus 0.05 mm
//   copper to edge        0.2 mm to a routed edge and 0.4 mm to a V-cut edge
//
// Source of the via ring and the routed edge of the oshpark_* rows, read on 2026-12-23. The pages show no date:
//   https://docs.oshpark.com/services/two-layer/   ring 5 mil, 15 mil from copper to the board edge
//   https://docs.oshpark.com/services/four-layer/  ring 4 mil, 15 mil from copper to the board edge
constexpr FabLimits kFabLimits[] = {
    // id, date, description
    //  track, spacing | PTH-copper outer, inner, NPTH-copper, PTH-hole, via-via, via-copper | via drill, pad, PTH ring
    //  | extra cost: drill below, drill to, pad below | via ring, copper to routed edge, copper to V-cut edge
    {"2026-standard-multilayer", "2026-12-23",
     "Standard multilayer rigid PCB reference profile (dated reference, not a live vendor quote)",
     90, 90, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450, 50, 200, 400, 1, std::nullopt, 2.0},
    {"2026-standard-2layer", "2026-12-23",
     "Standard 2-layer rigid PCB reference profile (dated reference, not a live vendor quote)",
     100, 100, 280, 300, 200, 450, 200, 200, 150, 250, 180, 200, 250, 450, 50, 200, 400, 1, 500.0, 2.0},
    {"jlcpcb_2l_standard", "2026-12-23",
     "JLCPCB capability page, 2 layers, 1 oz copper (dated reference, not a live vendor quote)",
     100, 100, 280, 300, 200, 450, 200, 200, 150, 250, 180, 200, 250, 450, 50, 200, 400, 1, 500.0, 2.0},
    // JLCPCB, 2-layer 2 oz row, read 2026-12-25. Use the metric values (6.5 mil is not exactly 0.16 mm).
    {"jlcpcb_2l_2oz", "2026-12-25",
     "JLCPCB capability page, 2 layers, 2 oz copper",
     160, 160, 280, 300, 200, 450, 200, 200, 150, 250, 254, 200, 250, 450, 50, 200, 400, 2, 500.0, 2.0},
    {"jlcpcb_4l_standard", "2026-12-23",
     "JLCPCB capability page, multilayer, 1 oz copper (dated reference, not a live vendor quote)",
     90, 90, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450, 50, 200, 400, 1, std::nullopt, 2.0},
    {"jlcpcb_6l_standard", "2026-12-23",
     "JLCPCB capability page, multilayer, 1 oz copper (dated reference, not a live vendor quote)",
     90, 90, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450, 50, 200, 400, 1, std::nullopt, 2.0},
    // Not confirmed: the track and the spacing. The capability page gives 0.09 mm for a multilayer board and 3 mil
    // (76.2 um) for an HDI board, and 75 um is below the two values. The HDI page gives the same 3 mil and the same via
    // drill and via pad (https://jlcpcb.com/help/article/hdi-pcb-capabilities-faq).
    {"jlcpcb_8l_hdi", "2026-12-23",
     "JLCPCB capability page, multilayer, 1 oz copper. The track and spacing limits are not confirmed "
     "(dated reference, not a live vendor quote)",
     75, 75, 280, 300, 200, 450, 200, 200, 150, 250, 150, 200, 250, 450, 50, 200, 400, 1, std::nullopt, 2.0},
    // The track, spacing, via drill, via pad, via ring and routed edge are OSH Park values. The other values are from the
    // profiles above, and OSH Park does not confirm them.
    {"oshpark_2l", "2026-12-16",
     "Standard 2-layer rigid PCB reference profile (dated reference, not a live vendor quote)",
     152.4, 152.4, 280, 300, 200, 450, 200, 200, 254, 508, 150, 300, 300, 450, 127, 381, std::nullopt, 1,
     std::nullopt, std::nullopt},
    {"oshpark_4l", "2026-12-16",
     "Standard multilayer rigid PCB reference profile (dated reference, not a live vendor quote)",
     127, 127, 280, 300, 200, 450, 200, 200, 254, 457.2, 150, 200, 250, 450, 101.6, 381, std::nullopt, 1,
     std::nullopt, std::nullopt},
};

}  // namespace

FabCapabilityProfile standard_multilayer_fab_profile_2026() {
    return *lookup_fab_capability_profile("2026-standard-multilayer");
}

FabCapabilityProfile standard_2layer_fab_profile_2026() {
    return *lookup_fab_capability_profile("2026-standard-2layer");
}

bool FabCapabilityProfile::offers(ViaProtectionType type) const {
    return std::find(via_protection_types.begin(), via_protection_types.end(), type) != via_protection_types.end();
}

std::optional<FabCapabilityProfile> lookup_fab_capability_profile(std::string_view id) {
    const std::string want = id.empty() ? "2026-standard-multilayer" : to_lower_ascii(id);
    for (const FabLimits& row : kFabLimits) {
        if (want != row.id) continue;
        FabCapabilityProfile p;
        p.id = row.id;
        p.effective_date = row.date;
        p.outer_copper_oz = row.outer_copper_oz;
        p.description = row.description;
        p.min_track_width_um = row.track;
        p.min_copper_spacing_um = row.spacing;
        p.pth_to_copper_outer_um = row.pth_to_copper_outer;
        p.pth_to_copper_inner_um = row.pth_to_copper_inner;
        p.npth_to_copper_um = row.npth_to_copper;
        p.pth_to_hole_um = row.pth_to_hole;
        p.via_to_via_um = row.via_to_via;
        p.via_to_copper_um = row.via_to_copper;
        p.min_via_drill_um = row.via_drill;
        p.min_via_pad_um = row.via_pad;
        p.min_pth_annular_ring_um = row.pth_ring;
        p.small_via_drill_surcharge_um = row.surcharge_drill;
        p.small_via_mid_drill_max_um = row.surcharge_mid_drill;
        p.small_via_mid_pad_min_um = row.surcharge_mid_pad;
        p.min_via_annular_ring_um = row.via_ring;
        p.min_copper_to_routed_edge_um = row.routed_edge;
        p.min_copper_to_vcut_edge_um = row.vcut_edge;
        p.min_plated_slot_width_um = row.plated_slot_width;
        p.min_plated_slot_length_ratio = row.plated_slot_ratio;
        p.ring_and_drill_min_layers = 2;
        if (p.id == "jlcpcb_8l_hdi") {
            p.unconfirmed_limits = {"min_track_width", "min_copper_spacing", "min_plated_slot_width"};
        } else if (p.id.rfind("oshpark", 0) == 0) {
            p.unconfirmed_limits = {"min_pth_annular_ring", "pth_to_copper_outer", "pth_to_copper_inner",
                                    "npth_to_copper",       "pth_to_hole",         "via_to_via",
                                    "via_to_copper"};
        } else if (!p.min_plated_slot_width_um) {
            p.unconfirmed_limits = {"min_plated_slot_width"};
        }
        if (p.id.rfind("2026-", 0) != 0) set_supplier_via_protection(p);
        detail::describe_fab_profile(p);
        return p;
    }
    return std::nullopt;
}

void set_supplier_via_protection(FabCapabilityProfile& profile) {
    // The JLCPCB page gives no layer limit, so the default list applies to each JLCPCB profile.
    if (profile.id.rfind("jlcpcb", 0) == 0) return;
    profile.via_protection_confirmed = false;
    profile.via_protection_source = "no source found";
    if (profile.id.rfind("oshpark", 0) == 0) {
        // The 4-layer page says that OSH Park tents vias and does not plug or fill them.
        profile.via_protection_types = {ViaProtectionType::None, ViaProtectionType::I};
        profile.via_protection_source = "OSH Park service page without a date, read 2026-12-25. Tenting only confirmed";
    }
}

namespace {

// The name in unconfirmed_limits of the limit that a finding compares.
std::string_view finding_limit_name(std::string_view code) {
    if (code == "fragile_sliver_connection") return "min_track_width";
    if (code == "copper_spacing_violation" || code == "copper_touching") return "min_copper_spacing";
    if (code == "copper_to_board_edge") return "min_copper_to_routed_edge";
    constexpr std::string_view below = "below_";  // for example below_min_via_drill
    return code.starts_with(below) ? code.substr(below.size()) : code;
}

}  // namespace

bool FabCapabilityProfile::finding_confirmed(std::string_view code) const {
    return limit_confirmed(finding_limit_name(code));
}

int FabProfileAuditReport::board_limit_failures() const {
    return static_cast<int>(std::count_if(hard_limit_findings.begin(), hard_limit_findings.end(),
                                          [this](const FabLimitFinding& f) { return profile.finding_confirmed(f.code); }));
}

int FabProfileAuditReport::unchecked_limits() const {
    return static_cast<int>(std::count_if(limits_not_checked.begin(), limits_not_checked.end(),
                                          [](const FabLimitGap& g) { return !g.partial; }));
}

namespace {

bool valid_limit_date(std::string_view date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') return false;
    auto part = [&](std::size_t start, std::size_t length) {
        unsigned value = 0;
        const auto* end = date.data() + start + length;
        const auto result = std::from_chars(date.data() + start, end, value);
        return result.ptr == end ? value : 0u;
    };
    const auto year = part(0, 4);
    return year && std::chrono::year_month_day{std::chrono::year{static_cast<int>(year)},
                                               std::chrono::month{part(5, 2)}, std::chrono::day{part(8, 2)}}.ok();
}

constexpr std::array<const char*, 17> kStandardFabLimits = {
    "min_copper_spacing",
    "min_copper_to_routed_edge",
    "min_copper_to_vcut_edge",
    "min_plated_slot_length_ratio",
    "min_plated_slot_width",
    "min_pth_annular_ring",
    "min_track_width",
    "min_via_annular_ring",
    "min_via_drill",
    "min_via_pad",
    "npth_to_copper",
    "pth_to_copper_inner",
    "pth_to_copper_outer",
    "pth_to_hole",
    "via_protection",
    "via_to_copper",
    "via_to_via",
};

std::optional<ViaProtectionType> parse_via_protection_type_name(std::string_view name) {
    if (name == "none") return ViaProtectionType::None;
    if (name == "I") return ViaProtectionType::I;
    if (name == "II") return ViaProtectionType::II;
    if (name == "III") return ViaProtectionType::III;
    if (name == "IV") return ViaProtectionType::IV;
    if (name == "V") return ViaProtectionType::V;
    if (name == "VI") return ViaProtectionType::VI;
    if (name == "VII") return ViaProtectionType::VII;
    return std::nullopt;
}

}  // namespace

std::vector<std::string> FabProfileAuditReport::unchecked_limit_names() const {
    std::set<std::string> names;
    if (layer_mismatch) {
        for (const char* lim : kStandardFabLimits) names.emplace(lim);
        if (profile.min_surface_pad_width_um) names.emplace("min_surface_pad_width");
        return {names.begin(), names.end()};
    }
    for (const auto& gap : limits_not_checked) {
        if (!gap.partial && gap.limit != "profile") names.insert(gap.limit);
    }
    for (const auto& lim : profile.unconfirmed_limits) {
        names.insert(lim);
    }
    auto check_pos = [&](const char* lim, double val) {
        if (!(val > 0.0)) names.emplace(lim);
    };
    auto check_opt = [&](const char* lim, const std::optional<double>& val) {
        if (!val || !(*val > 0.0)) names.emplace(lim);
    };
    check_pos("min_track_width", profile.min_track_width_um);
    check_pos("min_copper_spacing", profile.min_copper_spacing_um);
    check_pos("pth_to_copper_outer", profile.pth_to_copper_outer_um);
    check_pos("pth_to_copper_inner", profile.pth_to_copper_inner_um);
    check_pos("npth_to_copper", profile.npth_to_copper_um);
    check_pos("pth_to_hole", profile.pth_to_hole_um);
    check_pos("via_to_via", profile.via_to_via_um);
    check_pos("via_to_copper", profile.via_to_copper_um);
    check_pos("min_via_drill", profile.min_via_drill_um);
    check_pos("min_via_pad", profile.min_via_pad_um);
    check_pos("min_pth_annular_ring", profile.min_pth_annular_ring_um);
    check_opt("min_via_annular_ring", profile.min_via_annular_ring_um);
    check_opt("min_copper_to_routed_edge", profile.min_copper_to_routed_edge_um);
    check_opt("min_copper_to_vcut_edge", profile.min_copper_to_vcut_edge_um);
    check_opt("min_plated_slot_width", profile.min_plated_slot_width_um);
    check_opt("min_plated_slot_length_ratio", profile.min_plated_slot_length_ratio);
    // Board audits do not evaluate drill-file plated slots.
    if (!plated_slots.has_value()) {
        names.emplace("min_plated_slot_width");
        names.emplace("min_plated_slot_length_ratio");
    }
    // Via protection is unchecked when omitted, unconfirmed, or not evaluated (Gerber audit).
    if (!via_protection_checked || !profile.via_protection_confirmed || profile.via_protection_types.empty()) {
        names.emplace("via_protection");
    }
    return {names.begin(), names.end()};
}

FabLimitsFileResult parse_fab_limits_json(std::string_view json_text, std::string_view display_name) {
    FabLimitsFileResult res;
    detail::JsonValue root;
    std::string parse_err;
    detail::StrictJsonParser parser(json_text);
    if (!parser.parse(root, parse_err)) {
        res.error = "invalid JSON: " + parse_err;
        return res;
    }
    if (root.kind != detail::JsonValue::Kind::Object) {
        res.error = "root JSON value must be an object";
        return res;
    }

    static const std::set<std::string, std::less<>> kTopKeys = {
        "schema_version", "units", "limits", "name", "description",
        "effective_date", "copper_layers", "outer_copper_oz", "via_protection",
    };
    for (const auto& [key, val] : root.obj_val) {
        (void)val;
        if (!kTopKeys.contains(key)) {
            res.error = "unknown top-level key '" + key + "'";
            return res;
        }
    }

    if (const auto it = root.obj_val.find("schema_version"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::Number || !it->second.is_int || it->second.int_val != 1) {
            res.error = "schema_version must be integer 1";
            return res;
        }
    }

    const auto it_units = root.obj_val.find("units");
    if (it_units == root.obj_val.end()) {
        res.error = "missing required 'units' field (expected \"mm\" or \"um\")";
        return res;
    }
    if (it_units->second.kind != detail::JsonValue::Kind::String ||
        (it_units->second.str_val != "mm" && it_units->second.str_val != "um")) {
        res.error = "'units' must be \"mm\" or \"um\"";
        return res;
    }
    const std::string units = it_units->second.str_val;
    const double scale_to_um = (units == "mm") ? 1000.0 : 1.0;

    const auto it_limits = root.obj_val.find("limits");
    if (it_limits == root.obj_val.end() || it_limits->second.kind != detail::JsonValue::Kind::Object) {
        res.error = "missing required 'limits' object";
        return res;
    }

    FabCapabilityProfile p;
    p.source = "user-supplied";
    p.version = "user-supplied";
    p.id = display_name.empty() ? "user-supplied" : std::string(display_name);
    p.layer_scope = "any";
    p.outer_copper_oz = 0;
    p.expected_copper_layers = 0;
    p.ring_and_drill_min_layers = 0;
    p.description = "User-supplied fabrication limits (not a published vendor profile)";
    p.price_disclaimer = "User-supplied fabrication limits file; not a published vendor profile or live price quote.";
    p.via_protection_types.clear();
    p.via_protection_confirmed = false;
    p.via_protection_source = "omitted in user-supplied limits file";

    if (const auto it = root.obj_val.find("name"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String || it->second.str_val.empty()) {
            res.error = "'name' must be a non-empty string";
            return res;
        }
        p.id = it->second.str_val;
    }
    if (const auto it = root.obj_val.find("description"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String) {
            res.error = "'description' must be a string";
            return res;
        }
        p.description = it->second.str_val;
    }
    if (const auto it = root.obj_val.find("effective_date"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::String) {
            res.error = "'effective_date' must be a string";
            return res;
        }
        p.effective_date = it->second.str_val;
    }
    if (const auto it = root.obj_val.find("copper_layers"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::Number || !it->second.is_int || it->second.int_val <= 0 ||
            it->second.int_val > 64) {
            res.error = "'copper_layers' must be a positive integer (1..64)";
            return res;
        }
        p.expected_copper_layers = static_cast<int>(it->second.int_val);
        p.layer_scope = std::to_string(p.expected_copper_layers);
    }
    if (const auto it = root.obj_val.find("outer_copper_oz"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::Number || !it->second.is_int || it->second.int_val <= 0 ||
            it->second.int_val > 20) {
            res.error = "'outer_copper_oz' must be a positive integer (1..20)";
            return res;
        }
        p.outer_copper_oz = static_cast<int>(it->second.int_val);
    }
    if (const auto it = root.obj_val.find("via_protection"); it != root.obj_val.end()) {
        if (it->second.kind != detail::JsonValue::Kind::Array || it->second.arr_val.empty()) {
            res.error = "'via_protection' must be a non-empty array of IPC-4761 type names";
            return res;
        }
        std::set<ViaProtectionType> seen_vp;
        for (const auto& elem : it->second.arr_val) {
            if (elem.kind != detail::JsonValue::Kind::String) {
                res.error = "'via_protection' entries must be strings";
                return res;
            }
            const auto parsed_vp = parse_via_protection_type_name(elem.str_val);
            if (!parsed_vp) {
                res.error = "unknown via_protection type '" + elem.str_val +
                            "' (expected none, I, II, III, IV, V, VI, or VII)";
                return res;
            }
            if (!seen_vp.insert(*parsed_vp).second) {
                res.error = "duplicate via_protection type '" + elem.str_val + "'";
                return res;
            }
            p.via_protection_types.push_back(*parsed_vp);
        }
        p.via_protection_confirmed = true;
        p.via_protection_source = "user-supplied";
        p.sources.push_back({"via_protection", "user-supplied", p.effective_date, "User-supplied via protection", true});
    }

    auto read_pos_num = [&](const std::string& key, const detail::JsonValue& jv, double scale,
                            double& out_val) -> bool {
        if (jv.kind != detail::JsonValue::Kind::Number || !std::isfinite(jv.num_val) || !(jv.num_val > 0.0)) {
            res.error = "limit '" + key + "' must be a finite positive number";
            return false;
        }
        const double scaled = jv.num_val * scale;
        if (!std::isfinite(scaled) || !(scaled > 0.0)) {
            res.error = "limit '" + key + "' overflows after unit conversion";
            return false;
        }
        out_val = scaled;
        return true;
    };

    for (const auto& [key, val] : it_limits->second.obj_val) {
        double num = 0.0;
        if (key == "min_plated_slot_length_ratio") {
            if (!read_pos_num(key, val, 1.0, num)) return res;
            p.min_plated_slot_length_ratio = num;
            p.sources.push_back({key, "user-supplied", p.effective_date, "User-supplied ratio limit", true});
            continue;
        }
        if (!read_pos_num(key, val, scale_to_um, num)) return res;
        if (key == "min_track_width") p.min_track_width_um = num;
        else if (key == "min_surface_pad_width") {
            if (!valid_limit_date(p.effective_date)) {
                res.error = "min_surface_pad_width requires a valid effective_date (YYYY-MM-DD)";
                return res;
            }
            p.min_surface_pad_width_um = num;
        } else if (key == "min_copper_spacing") p.min_copper_spacing_um = num;
        else if (key == "pth_to_copper_outer") p.pth_to_copper_outer_um = num;
        else if (key == "pth_to_copper_inner") p.pth_to_copper_inner_um = num;
        else if (key == "npth_to_copper") p.npth_to_copper_um = num;
        else if (key == "pth_to_hole") p.pth_to_hole_um = num;
        else if (key == "via_to_via") p.via_to_via_um = num;
        else if (key == "via_to_copper") p.via_to_copper_um = num;
        else if (key == "min_via_drill") p.min_via_drill_um = num;
        else if (key == "min_via_pad") p.min_via_pad_um = num;
        else if (key == "min_pth_annular_ring") p.min_pth_annular_ring_um = num;
        else if (key == "min_via_annular_ring") p.min_via_annular_ring_um = num;
        else if (key == "min_copper_to_routed_edge") p.min_copper_to_routed_edge_um = num;
        else if (key == "min_copper_to_vcut_edge") p.min_copper_to_vcut_edge_um = num;
        else if (key == "min_plated_slot_width") p.min_plated_slot_width_um = num;
        else if (key == "small_via_drill_surcharge") p.small_via_drill_surcharge_um = num;
        else if (key == "small_via_mid_drill_max") p.small_via_mid_drill_max_um = num;
        else if (key == "small_via_mid_pad_min") p.small_via_mid_pad_min_um = num;
        else {
            res.error = "unknown limit key '" + key + "'";
            return res;
        }
        p.sources.push_back({key, "user-supplied", p.effective_date, "User-supplied limit (" + units + ")", true});
    }

    res.ok = true;
    res.profile = std::move(p);
    return res;
}

FabLimitsFileResult load_fab_limits_file(const std::string& path) {
    FabLimitsFileResult res;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        res.error = "cannot open file";
        return res;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    if (in.bad()) {
        res.error = "cannot read file";
        return res;
    }
    const std::string stem = std::filesystem::path(path).stem().string();
    return parse_fab_limits_json(buf.str(), stem.empty() ? "user-supplied" : stem);
}

namespace {

constexpr double kGeomEpsUm = 1e-4;

double ring_signed_area(const std::vector<Vec2>& ring) {
    const std::size_t n = ring.size();
    if (n < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = ring[i];
        const Vec2 b = ring[(i + 1) % n];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * area2;
}

bool boxes_within(const Box& a, const Box& b, double margin) {
    if (a.empty() || b.empty()) return false;
    return !(a.x1 + margin < b.x0 || b.x1 + margin < a.x0 || a.y1 + margin < b.y0 ||
             b.y1 + margin < a.y0);
}

bool point_in_island_rings(Vec2 p, const std::vector<Vec2>& outer,
                           const std::vector<std::vector<Vec2>>& holes, const Box& bbox) {
    if (!bbox.inflated(kZeroGap).contains(p)) return false;
    if (!point_in_polygon(p, outer)) return false;
    for (const auto& h : holes) {
        if (point_in_polygon(p, h)) return false;
    }
    return true;
}

struct ClosestPairResult {
    double dist_um = std::numeric_limits<double>::infinity();
    Vec2 mid_um{};
};

ClosestPairResult island_to_island_distance(const GerberCopperIsland& a, const GerberCopperIsland& b,
                                            double early_limit) {
    ClosestPairResult res;
    if (!boxes_within(a.bbox_um, b.bbox_um, early_limit)) return res;

    // If a vertex of one lies inside the other, distance is 0.
    if (!a.outer_um.empty() && point_in_island_rings(a.outer_um[0], b.outer_um, b.holes_um, b.bbox_um)) {
        return {0.0, a.outer_um[0]};
    }
    if (!b.outer_um.empty() && point_in_island_rings(b.outer_um[0], a.outer_um, a.holes_um, a.bbox_um)) {
        return {0.0, b.outer_um[0]};
    }

    struct Seg {
        Vec2 p, q;
        Box bb;
    };
    auto collect = [](const GerberCopperIsland& isl, const Box& filter, double pad, std::vector<Seg>& out) {
        auto add_ring = [&](const std::vector<Vec2>& ring) {
            const std::size_t n = ring.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 p = ring[i];
                const Vec2 q = ring[(i + 1) % n];
                Box bb;
                bb.add(p);
                bb.add(q);
                if (boxes_within(bb, filter, pad)) out.push_back({p, q, bb});
            }
        };
        add_ring(isl.outer_um);
        for (const auto& h : isl.holes_um) add_ring(h);
    };

    std::vector<Seg> ea, eb;
    collect(a, b.bbox_um, early_limit, ea);
    if (ea.empty()) return res;
    collect(b, a.bbox_um, early_limit, eb);
    if (eb.empty()) return res;

    auto closest_pt_on_seg = [](Vec2 p, Vec2 s0, Vec2 s1) -> Vec2 {
        const Vec2 d = s1 - s0;
        const double l2 = dot(d, d);
        if (l2 <= 1e-18) return s0;
        const double t = std::clamp(dot(p - s0, d) / l2, 0.0, 1.0);
        return s0 + d * t;
    };

    for (const auto& s1 : ea) {
        for (const auto& s2 : eb) {
            if (!boxes_within(s1.bb, s2.bb, std::min(res.dist_um, early_limit))) continue;
            const double d = dist_segment_segment(s1.p, s1.q, s2.p, s2.q);
            if (d < res.dist_um) {
                res.dist_um = d;
                // Compute closest midpoint among endpoint projections.
                const std::array<std::pair<Vec2, Vec2>, 4> cands = {{
                    {s1.p, closest_pt_on_seg(s1.p, s2.p, s2.q)},
                    {s1.q, closest_pt_on_seg(s1.q, s2.p, s2.q)},
                    {closest_pt_on_seg(s2.p, s1.p, s1.q), s2.p},
                    {closest_pt_on_seg(s2.q, s1.p, s1.q), s2.q},
                }};
                double best_pair_d = std::numeric_limits<double>::infinity();
                Vec2 best_mid = (s1.p + s2.p) * 0.5;
                for (const auto& [pa, pb] : cands) {
                    const double pd = norm(pa - pb);
                    if (pd < best_pair_d) {
                        best_pair_d = pd;
                        best_mid = (pa + pb) * 0.5;
                    }
                }
                res.mid_um = best_mid;
                if (res.dist_um <= kZeroGap) return res;
            }
        }
    }
    return res;
}

double hole_to_island_distance(const GerberHole& h, const Box& hbox, const GerberCopperIsland& isl) {
    const double r = h.diameter_um * 0.5;
    const bool is_cap = h.is_slot && norm(h.end_um - h.start_um) > kZeroGap;
    if (point_in_island_rings(h.start_um, isl.outer_um, isl.holes_um, isl.bbox_um)) return 0.0;
    if (is_cap && point_in_island_rings(h.end_um, isl.outer_um, isl.holes_um, isl.bbox_um)) return 0.0;

    if (!isl.outer_um.empty()) {
        const double d0 = is_cap ? dist_point_segment(isl.outer_um[0], h.start_um, h.end_um)
                                 : norm(isl.outer_um[0] - h.start_um);
        if (d0 <= r + kZeroGap) return 0.0;
    }

    double best_center_dist = std::numeric_limits<double>::infinity();
    auto scan_ring = [&](const std::vector<Vec2>& ring) {
        const std::size_t n = ring.size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 a = ring[i];
            const Vec2 b = ring[(i + 1) % n];
            const double d = is_cap ? dist_segment_segment(h.start_um, h.end_um, a, b)
                                    : dist_point_segment(h.start_um, a, b);
            if (d < best_center_dist) best_center_dist = d;
        }
    };
    (void)hbox;
    scan_ring(isl.outer_um);
    for (const auto& hole_ring : isl.holes_um) scan_ring(hole_ring);
    return std::max(0.0, best_center_dist - r);
}

bool hole_touches_eroded_island(const GerberHole& h, const Box& hbox, const FabErodedIsland& eisl,
                                const detail::GerberBoxIndex& cutouts) {
    if (!boxes_within(hbox, eisl.bbox_um, kZeroGap)) return false;
    const double r = h.diameter_um * 0.5;
    const bool is_cap = h.is_slot && norm(h.end_um - h.start_um) > kZeroGap;
    // A plane can have thousands of cutouts. Only a ring that overlaps
    // the drill box can contain an endpoint or touch the drill wall.
    const auto nearby = cutouts.query(hbox, kZeroGap);
    const auto inside = [&](Vec2 p) {
        if (!eisl.bbox_um.inflated(kZeroGap).contains(p) || !point_in_polygon(p, eisl.outer_um)) return false;
        for (const auto i : nearby)
            if (point_in_polygon(p, eisl.holes_um[i])) return false;
        return true;
    };
    if (inside(h.start_um) || (is_cap && inside(h.end_um))) return true;
    if (!eisl.outer_um.empty()) {
        const double d0 = is_cap ? dist_point_segment(eisl.outer_um[0], h.start_um, h.end_um)
                                 : norm(eisl.outer_um[0] - h.start_um);
        if (d0 <= r + kZeroGap) return true;
    }
    auto ring_hit = [&](const std::vector<Vec2>& ring) -> bool {
        const std::size_t n = ring.size();
        for (std::size_t i = 0; i < n; ++i) {
            const double d = is_cap ? dist_segment_segment(h.start_um, h.end_um, ring[i], ring[(i + 1) % n])
                                    : dist_point_segment(h.start_um, ring[i], ring[(i + 1) % n]);
            if (d <= r + kZeroGap) return true;
        }
        return false;
    };
    if (ring_hit(eisl.outer_um)) return true;
    for (const auto i : nearby) {
        if (ring_hit(eisl.holes_um[i])) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Exact-Signed-Distance Quadtree Erosion for GerberCopperIsland
// ---------------------------------------------------------------------------

struct BoundaryEdgeIndex {
    struct Edge {
        Vec2 a, b;
        Box bb;
    };

    const GerberCopperIsland* island = nullptr;
    std::vector<Edge> edges;
    std::vector<std::pair<std::size_t, std::size_t>> ring_ranges;
    bool use_grid = false;
    int nx = 1;
    int ny = 1;
    double x0 = 0.0;
    double y0 = 0.0;
    double cell_w = 1.0;
    double cell_h = 1.0;
    std::vector<std::vector<std::uint32_t>> grid;
    // Y-strip spatial index for O(1) amortized even-odd point-in-island queries.
    int n_ystrips = 0;
    double ystrip_h = 1.0;
    std::vector<std::vector<std::uint32_t>> ystrips;
    mutable std::vector<std::uint32_t> stamp;
    mutable std::uint32_t gen = 0;

    explicit BoundaryEdgeIndex(const GerberCopperIsland& isl) : island(&isl) {
        auto add_ring = [&](const std::vector<Vec2>& ring) {
            const std::size_t start_ei = edges.size();
            const std::size_t n = ring.size();
            for (std::size_t i = 0; i < n; ++i) {
                const Vec2 a = ring[i];
                const Vec2 b = ring[(i + 1) % n];
                if (norm(b - a) <= 1e-9) continue;
                Box bb;
                bb.add(a);
                bb.add(b);
                edges.push_back({a, b, bb});
            }
            if (edges.size() > start_ei) {
                ring_ranges.emplace_back(start_ei, edges.size());
            }
        };
        add_ring(isl.outer_um);
        for (const auto& h : isl.holes_um) add_ring(h);

        if (edges.size() > 48 && !isl.bbox_um.empty()) {
            use_grid = true;
            const double w = std::max(isl.bbox_um.x1 - isl.bbox_um.x0, 1.0);
            const double h = std::max(isl.bbox_um.y1 - isl.bbox_um.y0, 1.0);
            const int target = static_cast<int>(std::clamp(std::sqrt(static_cast<double>(edges.size())), 4.0, 48.0));
            nx = std::max(1, target);
            ny = std::max(1, target);
            x0 = isl.bbox_um.x0;
            y0 = isl.bbox_um.y0;
            cell_w = w / static_cast<double>(nx);
            cell_h = h / static_cast<double>(ny);
            grid.assign(static_cast<std::size_t>(nx * ny), {});
            // Short edges on large pours need finer strips. Limit replication
            // for long edges by the sum of their vertical spans.
            double spans = 0;
            for (const auto& edge : edges) spans += edge.bb.y1 - edge.bb.y0;
            const double count = static_cast<double>(edges.size());
            const double cap = std::clamp(4 * count * h / std::max(h, spans), 128.0, 4096.0);
            n_ystrips = static_cast<int>(std::clamp(count / 16, 16.0, cap));
            ystrip_h = h / static_cast<double>(n_ystrips);
            ystrips.assign(static_cast<std::size_t>(n_ystrips), {});
            stamp.assign(edges.size(), 0);
            for (std::size_t ei = 0; ei < edges.size(); ++ei) {
                const auto& bb = edges[ei].bb;
                const int gx0 = std::clamp(static_cast<int>(std::floor((bb.x0 - x0) / cell_w)), 0, nx - 1);
                const int gx1 = std::clamp(static_cast<int>(std::floor((bb.x1 - x0) / cell_w)), 0, nx - 1);
                const int gy0 = std::clamp(static_cast<int>(std::floor((bb.y0 - y0) / cell_h)), 0, ny - 1);
                const int gy1 = std::clamp(static_cast<int>(std::floor((bb.y1 - y0) / cell_h)), 0, ny - 1);
                for (int gy = gy0; gy <= gy1; ++gy) {
                    for (int gx = gx0; gx <= gx1; ++gx) {
                        grid[static_cast<std::size_t>(gy * nx + gx)].push_back(static_cast<std::uint32_t>(ei));
                    }
                }
                const int sy0 = std::clamp(static_cast<int>(std::floor((bb.y0 - y0) / ystrip_h)), 0, n_ystrips - 1);
                const int sy1 = std::clamp(static_cast<int>(std::floor((bb.y1 - y0) / ystrip_h)), 0, n_ystrips - 1);
                for (int sy = sy0; sy <= sy1; ++sy) {
                    ystrips[static_cast<std::size_t>(sy)].push_back(static_cast<std::uint32_t>(ei));
                }
            }
        }
    }

    bool fast_point_in_island(Vec2 p) const {
        if (!island->bbox_um.inflated(kZeroGap).contains(p)) return false;
        if (!use_grid) {
            return point_in_island_rings(p, island->outer_um, island->holes_um, island->bbox_um);
        }
        const int sy = std::clamp(static_cast<int>(std::floor((p.y - y0) / ystrip_h)), 0, n_ystrips - 1);
        bool inside = false;
        for (std::uint32_t ei : ystrips[static_cast<std::size_t>(sy)]) {
            const auto& e = edges[ei];
            if ((e.a.y > p.y) != (e.b.y > p.y)) {
                const double x_int = e.a.x + (p.y - e.a.y) * (e.b.x - e.a.x) / (e.b.y - e.a.y);
                if (p.x < x_int) inside = !inside;
            }
        }
        return inside;
    }

    // `nearest` gets the number of the nearest edge.
    double unsigned_dist(Vec2 p, std::size_t* nearest = nullptr) const {
        if (edges.empty()) return std::numeric_limits<double>::infinity();
        double best = std::numeric_limits<double>::infinity();
        const auto visit_edge = [&](std::size_t ei) {
            const auto& box = edges[ei].bb;
            if (p.x > box.x1 + best || p.x < box.x0 - best ||
                p.y > box.y1 + best || p.y < box.y0 - best) return;
            const double d = dist_point_segment(p, edges[ei].a, edges[ei].b);
            if (d >= best) return;
            best = d;
            if (nearest) *nearest = ei;
        };
        if (!use_grid) {
            for (std::size_t ei = 0; ei < edges.size(); ++ei) visit_edge(ei);
            return best;
        }
        ++gen;
        if (gen == 0) {
            std::fill(stamp.begin(), stamp.end(), 0);
            gen = 1;
        }
        const int cx = std::clamp(static_cast<int>(std::floor((p.x - x0) / cell_w)), 0, nx - 1);
        const int cy = std::clamp(static_cast<int>(std::floor((p.y - y0) / cell_h)), 0, ny - 1);
        const int max_ring = std::max(std::max(cx, nx - 1 - cx), std::max(cy, ny - 1 - cy));

        auto cell_box_dist = [&](int gx, int gy) -> double {
            const double bx0 = x0 + static_cast<double>(gx) * cell_w;
            const double bx1 = bx0 + cell_w;
            const double by0 = y0 + static_cast<double>(gy) * cell_h;
            const double by1 = by0 + cell_h;
            const double dx = p.x < bx0 ? (bx0 - p.x) : (p.x > bx1 ? (p.x - bx1) : 0.0);
            const double dy = p.y < by0 ? (by0 - p.y) : (p.y > by1 ? (p.y - by1) : 0.0);
            return std::sqrt(dx * dx + dy * dy);
        };

        auto visit_cell = [&](int gx, int gy) {
            if (cell_box_dist(gx, gy) >= best) return;
            for (std::uint32_t ei : grid[static_cast<std::size_t>(gy * nx + gx)]) {
                if (stamp[ei] == gen) continue;
                stamp[ei] = gen;
                visit_edge(ei);
            }
        };

        for (int ring = 0; ring <= max_ring; ++ring) {
            if (ring == 0) {
                visit_cell(cx, cy);
            } else {
                // Lower bound to any cell in this Chebyshev ring.
                const double min_dx = ring > 1 ? static_cast<double>(ring - 1) * cell_w : 0.0;
                const double min_dy = ring > 1 ? static_cast<double>(ring - 1) * cell_h : 0.0;
                if (std::min(min_dx, min_dy) >= best) break;

                const int gx0 = std::max(0, cx - ring);
                const int gx1 = std::min(nx - 1, cx + ring);
                const int gy0 = std::max(0, cy - ring);
                const int gy1 = std::min(ny - 1, cy + ring);
                if (cy - ring >= 0) {
                    for (int gx = gx0; gx <= gx1; ++gx) visit_cell(gx, cy - ring);
                }
                if (cy + ring < ny) {
                    for (int gx = gx0; gx <= gx1; ++gx) visit_cell(gx, cy + ring);
                }
                // The rows above include the corners. A row outside the grid did not run, so the
                // columns must then include the first or last row of the grid.
                const int col_y0 = cy - ring >= 0 ? gy0 + 1 : gy0;
                const int col_y1 = cy + ring < ny ? gy1 - 1 : gy1;
                if (cx - ring >= 0) {
                    for (int gy = col_y0; gy <= col_y1; ++gy) visit_cell(cx - ring, gy);
                }
                if (cx + ring < nx) {
                    for (int gy = col_y0; gy <= col_y1; ++gy) visit_cell(cx + ring, gy);
                }
            }
        }
        return best;
    }

    // known_inside: +1 = known strictly inside, -1 = known strictly outside, 0 = unknown.
    double signed_dist(Vec2 p, int known_inside = 0, std::size_t* nearest = nullptr) const {
        const double ud = unsigned_dist(p, nearest);
        if (known_inside > 0) return ud;
        if (known_inside < 0) return -ud;
        const bool inside = fast_point_in_island(p);
        return inside ? ud : -ud;
    }

    Vec2 closest_point(std::size_t ei, Vec2 p) const {
        const auto& e = edges[ei];
        const Vec2 d = e.b - e.a;
        return e.a + d * std::clamp(dot(p - e.a, d) / dot(d, d), 0.0, 1.0);
    }
};

struct QLeaf {
    std::int64_t ix0 = 0;
    std::int64_t iy0 = 0;
    std::int64_t step = 1;
    double dist_um = 0.0;
    bool surviving = false;
    bool strictly_surviving = false;
};

struct ErodedIslandDecomp {
    double ox = 0.0;
    double oy = 0.0;
    double min_cell = 5.0;
    std::vector<QLeaf> leaves;
    std::vector<std::vector<int>> adj;
    std::vector<std::vector<int>> surviving_adj;
    std::vector<int> leaf_comp;  // -1 if ErodedInterior, else 0..num_comps-1
    std::vector<FabErodedIsland> components;
};

// Extract exact rectilinear boundary rings from a set of disjoint surviving integer grid squares.
void extract_rectilinear_rings(const std::vector<QLeaf>& leaves, const std::vector<int>& member_indices,
                               double ox, double oy, double min_cell,
                               std::vector<Vec2>& out_outer,
                               std::vector<std::vector<Vec2>>& out_holes,
                               double& out_area_um2, Box& out_bbox) {
    out_outer.clear();
    out_holes.clear();
    out_area_um2 = 0.0;
    out_bbox = Box{};

    // Collect directed horizontal and vertical boundary edges using exact 1D interval sweep.
    struct Event {
        std::int64_t pos;
        int delta;
        bool operator<(const Event& o) const {
            if (pos != o.pos) return pos < o.pos;
            return delta < o.delta;
        }
    };
    std::map<std::int64_t, std::vector<Event>> h_events;  // keyed by y
    std::map<std::int64_t, std::vector<Event>> v_events;  // keyed by x

    for (int li : member_indices) {
        const auto& lf = leaves[static_cast<std::size_t>(li)];
        const std::int64_t ix1 = lf.ix0 + lf.step;
        const std::int64_t iy1 = lf.iy0 + lf.step;
        const double side = static_cast<double>(lf.step) * min_cell;
        out_area_um2 += side * side;
        out_bbox.add(Vec2{ox + static_cast<double>(lf.ix0) * min_cell,
                          oy + static_cast<double>(lf.iy0) * min_cell});
        out_bbox.add(Vec2{ox + static_cast<double>(ix1) * min_cell,
                          oy + static_cast<double>(iy1) * min_cell});
        // Bottom edge (y = iy0): +1 (left-to-right CCW)
        h_events[lf.iy0].push_back({lf.ix0, +1});
        h_events[lf.iy0].push_back({ix1, -1});
        // Top edge (y = iy1): -1 (right-to-left CCW)
        h_events[iy1].push_back({lf.ix0, -1});
        h_events[iy1].push_back({ix1, +1});
        // Right edge (x = ix1): +1 (bottom-to-top CCW)
        v_events[ix1].push_back({lf.iy0, +1});
        v_events[ix1].push_back({iy1, -1});
        // Left edge (x = ix0): -1 (top-to-bottom CCW)
        v_events[lf.ix0].push_back({lf.iy0, -1});
        v_events[lf.ix0].push_back({iy1, +1});
    }

    using GridPt = std::pair<std::int64_t, std::int64_t>;
    struct DirEdge {
        GridPt from;
        GridPt to;
        bool used = false;
    };
    std::vector<DirEdge> dir_edges;

    for (auto& [y, evs] : h_events) {
        std::sort(evs.begin(), evs.end());
        int net = 0;
        std::size_t i = 0;
        while (i < evs.size()) {
            const std::int64_t x_cur = evs[i].pos;
            while (i < evs.size() && evs[i].pos == x_cur) {
                net += evs[i].delta;
                ++i;
            }
            if (i < evs.size() && evs[i].pos > x_cur) {
                if (net == +1) dir_edges.push_back({{x_cur, y}, {evs[i].pos, y}, false});
                else if (net == -1) dir_edges.push_back({{evs[i].pos, y}, {x_cur, y}, false});
            }
        }
    }
    for (auto& [x, evs] : v_events) {
        std::sort(evs.begin(), evs.end());
        int net = 0;
        std::size_t i = 0;
        while (i < evs.size()) {
            const std::int64_t y_cur = evs[i].pos;
            while (i < evs.size() && evs[i].pos == y_cur) {
                net += evs[i].delta;
                ++i;
            }
            if (i < evs.size() && evs[i].pos > y_cur) {
                if (net == +1) dir_edges.push_back({{x, y_cur}, {x, evs[i].pos}, false});
                else if (net == -1) dir_edges.push_back({{x, evs[i].pos}, {x, y_cur}, false});
            }
        }
    }

    std::map<GridPt, std::vector<std::size_t>> outgoing;
    for (std::size_t ei = 0; ei < dir_edges.size(); ++ei) {
        outgoing[dir_edges[ei].from].push_back(ei);
    }

    auto dir_code = [](GridPt a, GridPt b) -> int {
        if (b.first > a.first) return 0;   // +X
        if (b.second > a.second) return 1; // +Y
        if (b.first < a.first) return 2;   // -X
        return 3;                          // -Y
    };

    std::vector<std::vector<Vec2>> loops;
    for (std::size_t start_e = 0; start_e < dir_edges.size(); ++start_e) {
        if (dir_edges[start_e].used) continue;
        std::vector<GridPt> gpts;
        std::size_t cur_e = start_e;
        const GridPt start_v = dir_edges[start_e].from;
        for (std::size_t guard = 0; guard <= dir_edges.size(); ++guard) {
            dir_edges[cur_e].used = true;
            gpts.push_back(dir_edges[cur_e].from);
            const GridPt next_v = dir_edges[cur_e].to;
            if (next_v == start_v) break;
            const int prev_dir = dir_code(dir_edges[cur_e].from, next_v);
            auto it = outgoing.find(next_v);
            if (it == outgoing.end()) break;
            // Pick sharpest right turn (or straight, then left) to keep loops non-crossing.
            std::size_t best_next = std::numeric_limits<std::size_t>::max();
            int best_prio = 99;
            for (std::size_t cand : it->second) {
                if (dir_edges[cand].used) continue;
                const int nd = dir_code(dir_edges[cand].from, dir_edges[cand].to);
                // Right turn = (prev_dir + 3) % 4 -> prio 0; straight -> 1; left -> 2; reverse -> 3.
                const int diff = (nd - prev_dir + 4) % 4;
                const int prio = (diff == 3) ? 0 : (diff == 0 ? 1 : (diff == 1 ? 2 : 3));
                if (prio < best_prio) {
                    best_prio = prio;
                    best_next = cand;
                }
            }
            if (best_next == std::numeric_limits<std::size_t>::max()) break;
            cur_e = best_next;
        }
        if (gpts.size() < 3) continue;
        // Remove collinear consecutive grid vertices.
        std::vector<GridPt> simp;
        simp.reserve(gpts.size());
        const std::size_t gn = gpts.size();
        for (std::size_t i = 0; i < gn; ++i) {
            const GridPt prev = gpts[(i + gn - 1) % gn];
            const GridPt curr = gpts[i];
            const GridPt next = gpts[(i + 1) % gn];
            const bool col_x = (prev.first == curr.first && curr.first == next.first);
            const bool col_y = (prev.second == curr.second && curr.second == next.second);
            if (!col_x && !col_y) simp.push_back(curr);
        }
        if (simp.size() < 3) continue;
        std::vector<Vec2> ring;
        ring.reserve(simp.size());
        for (const auto& gp : simp) {
            ring.push_back({ox + static_cast<double>(gp.first) * min_cell,
                            oy + static_cast<double>(gp.second) * min_cell});
        }
        loops.push_back(std::move(ring));
    }

    // Largest positive-area loop is the outer ring; negative-area loops are holes.
    double best_pos_area = -1.0;
    std::size_t best_outer_idx = std::numeric_limits<std::size_t>::max();
    for (std::size_t i = 0; i < loops.size(); ++i) {
        const double a = ring_signed_area(loops[i]);
        if (a > best_pos_area) {
            best_pos_area = a;
            best_outer_idx = i;
        }
    }
    if (best_outer_idx != std::numeric_limits<std::size_t>::max()) {
        out_outer = loops[best_outer_idx];
        for (std::size_t i = 0; i < loops.size(); ++i) {
            if (i == best_outer_idx) continue;
            if (ring_signed_area(loops[i]) < -1e-6) out_holes.push_back(loops[i]);
        }
    }
}

bool is_convex_ccw_ring(const std::vector<Vec2>& ring) {
    const std::size_t n = ring.size();
    if (n < 3) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = ring[i];
        const Vec2 b = ring[(i + 1) % n];
        const Vec2 c = ring[(i + 2) % n];
        if (cross(b - a, c - b) < -1e-4) return false;
    }
    return true;
}

// The Gerber reader changes a circle to a polygon that is at most 0.2 um smaller on each side.
constexpr double kPolygonWidthErrorUm = 0.4;
constexpr double kTouchUm = 1e-6;
constexpr double kParallelDot = -0.999;  // ~2.56 deg between opposite walls

struct BottleneckPoint {
    Vec2 pos_um{};
    double width_um = 0.0;
};

struct TangentCircle {
    double r = 0.0;
    Vec2 center{};
    std::size_t opp_edge = std::numeric_limits<std::size_t>::max();
    bool parallel = false;
};

// Grow the largest inscribed circle tangent to boundary point `from` along inward unit normal `normal`,
// capped at `max_r`. Also identifies the opposite stopping edge and whether it is parallel.
TangentCircle grow_tangent_circle(const BoundaryEdgeIndex& index, Vec2 from, Vec2 normal, double max_r) {
    TangentCircle tc;
    if (max_r <= 0.0) {
        tc.center = from;
        return tc;
    }
    const auto fits = [&](double r) { return index.signed_dist(from + normal * r) >= r - kTouchUm; };
    double lo = fits(max_r) ? max_r : 0.0;
    double hi = max_r;
    while (hi - lo > kTouchUm) {
        const double mid = 0.5 * (lo + hi);
        (fits(mid) ? lo : hi) = mid;
    }
    tc.r = lo;
    tc.center = from + normal * lo;
    if (lo > 2.0 * kTouchUm && lo < max_r - kTouchUm) {
        const double probe_delta = std::min(1e-3, 0.25 * lo);
        std::size_t opp = 0;
        index.unsigned_dist(from + normal * (lo + probe_delta), &opp);
        tc.opp_edge = opp;
        const Vec2 opp_touch = index.closest_point(opp, tc.center);
        const Vec2 opp_d = index.edges[opp].b - index.edges[opp].a;
        const double opp_len = norm(opp_d);
        const Vec2 u_vec = tc.center - opp_touch;
        const double u_len = norm(u_vec);
        if (opp_len > 1e-9 && u_len > 1e-9) {
            const Vec2 opp_n = Vec2{-opp_d.y, opp_d.x} * (1.0 / opp_len);
            const Vec2 u = u_vec * (1.0 / u_len);
            tc.parallel = (dot(normal, opp_n) <= kParallelDot && dot(normal, u) <= kParallelDot);
        }
    }
    return tc;
}

// Exact branch-and-bound for max_{p in square(box_center, box_half)} signed_dist(p), capped at goal_r.
// When only_goal is true, stops as soon as any point in the square reaches goal_r - kTouchUm,
// or as soon as every remaining sub-square has upper bound below goal_r - kTouchUm.
BottleneckPoint max_dist_in_square(const BoundaryEdgeIndex& index, Vec2 box_center, double box_half,
                                   double goal_r, bool only_goal, double stop_um, int max_evals = 512) {
    const double qx0 = box_center.x - box_half;
    const double qx1 = box_center.x + box_half;
    const double qy0 = box_center.y - box_half;
    const double qy1 = box_center.y + box_half;
    const auto clamp_box = [&](Vec2 p) -> Vec2 {
        return {std::clamp(p.x, qx0, qx1), std::clamp(p.y, qy0, qy1)};
    };

    double best_r = -std::numeric_limits<double>::infinity();
    Vec2 best_pos = box_center;
    const auto try_pt = [&](Vec2 p, std::size_t* nearest = nullptr) {
        const double r = index.signed_dist(p, 0, nearest);
        if (r > best_r) {
            best_r = r;
            best_pos = p;
        }
        return r;
    };
    const auto sq_corners = [](double h) {
        return std::array{Vec2{-h, -h}, Vec2{h, -h}, Vec2{-h, h}, Vec2{h, h}};
    };

    const double target = goal_r - kTouchUm;
    std::size_t near0 = 0;
    const double r0 = try_pt(box_center, &near0);
    if (only_goal && best_r >= target) return {best_pos, 2.0 * best_r};
    double root_bound = r0 + box_half * std::numbers::sqrt2;
    if (only_goal && root_bound < target) return {best_pos, 2.0 * std::max(0.0, best_r)};

    const auto tighten_two_edge = [&](Vec2 c, double h, double rc, std::size_t near_e, double& bound_io) -> bool {
        if (rc <= 0.0) return false;
        const Vec2 touch = index.closest_point(near_e, c);
        std::size_t opp_e = near_e;
        index.unsigned_dist(c * 2.0 - touch, &opp_e);
        if (opp_e == near_e) return false;
        const Vec2 opp_touch = index.closest_point(opp_e, c);
        try_pt(clamp_box((touch + opp_touch) * 0.5));
        if (only_goal && best_r >= target) return true;
        const Vec2 diff = c - touch;
        const double dn = norm(diff);
        if (dn > 1e-9) {
            const Vec2 n = diff * (1.0 / dn);
            const double opp_d = dist_point_segment(touch, index.edges[opp_e].a, index.edges[opp_e].b);
            try_pt(clamp_box(touch + n * (0.5 * opp_d)));
            if (only_goal && best_r >= target) return true;
        }
        double largest = 0.0;
        for (const Vec2 step : sq_corners(h)) {
            const Vec2 v = c + step;
            const double d1 = norm(index.closest_point(near_e, v) - v);
            const double d2 = norm(index.closest_point(opp_e, v) - v);
            largest = std::max(largest, 0.5 * (d1 + d2));
        }
        bound_io = std::min(bound_io, largest);
        return false;
    };

    if (tighten_two_edge(box_center, box_half, r0, near0, root_bound)) {
        return {best_pos, 2.0 * best_r};
    }
    if (only_goal && root_bound < target) return {best_pos, 2.0 * std::max(0.0, best_r)};
    if (!only_goal && root_bound <= best_r + stop_um) return {best_pos, 2.0 * std::max(0.0, best_r)};

    for (const Vec2 step : sq_corners(box_half)) {
        try_pt(box_center + step);
        if (only_goal && best_r >= target) return {best_pos, 2.0 * best_r};
    }
    if (!only_goal && root_bound <= best_r + stop_um) return {best_pos, 2.0 * std::max(0.0, best_r)};

    struct Sq {
        double bound;
        double half;
        Vec2 center;
        bool operator<(const Sq& o) const {
            if (std::fabs(bound - o.bound) > 1e-12) return bound < o.bound;
            if (std::fabs(center.x - o.center.x) > 1e-12) return center.x > o.center.x;
            return center.y > o.center.y;
        }
    };
    std::priority_queue<Sq> pq;
    pq.push({root_bound, box_half, box_center});
    int evals = 0;
    while (!pq.empty() && evals < max_evals) {
        const Sq sq = pq.top();
        pq.pop();
        if (only_goal && sq.bound < target) break;
        if (!only_goal && sq.bound <= best_r + stop_um) break;
        if (sq.half <= stop_um * 0.5) continue;
        const double ch = 0.5 * sq.half;
        for (const Vec2 step : sq_corners(ch)) {
            ++evals;
            const Vec2 cc = sq.center + step;
            std::size_t ne = 0;
            const double rc = try_pt(cc, &ne);
            if (only_goal && best_r >= target) return {best_pos, 2.0 * best_r};
            double b = rc + ch * std::numbers::sqrt2;
            if (only_goal && b < target) continue;
            if (!only_goal && b <= best_r + stop_um) continue;
            if (tighten_two_edge(cc, ch, rc, ne, b)) return {best_pos, 2.0 * best_r};
            if (only_goal && b < target) continue;
            if (!only_goal && b <= best_r + stop_um) continue;
            pq.push({b, ch, cc});
        }
    }
    return {best_pos, 2.0 * std::max(0.0, best_r)};
}

// Exact 1D branch-and-bound test: does any point on segment [s0, s1] have signed_dist >= target_r - kTouchUm?
bool segment_reaches_radius(const BoundaryEdgeIndex& index, Vec2 s0, Vec2 s1, double target_r) {
    const double target = target_r - kTouchUm;
    if (index.signed_dist(s0) >= target) return true;
    if (index.signed_dist(s1) >= target) return true;
    const Vec2 dseg = s1 - s0;
    const double seg_len = norm(dseg);
    if (seg_len <= 1e-9) return false;
    const double seg_l2 = seg_len * seg_len;
    const auto project_seg = [&](Vec2 p) -> Vec2 {
        const double t = std::clamp(dot(p - s0, dseg) / seg_l2, 0.0, 1.0);
        return s0 + dseg * t;
    };

    struct Interval {
        double bound;
        double t0;
        double t1;
        bool operator<(const Interval& o) const {
            if (std::fabs(bound - o.bound) > 1e-12) return bound < o.bound;
            return t0 > o.t0;
        }
    };
    auto eval_interval = [&](double t0, double t1, double& out_bound) -> bool {
        const double tm = 0.5 * (t0 + t1);
        const Vec2 pm = s0 + dseg * tm;
        std::size_t near_e = 0;
        const double rm = index.signed_dist(pm, 0, &near_e);
        if (rm >= target) return true;
        out_bound = rm + 0.5 * (t1 - t0) * seg_len;
        if (out_bound < target) return false;
        if (rm > 0.0) {
            const Vec2 touch = index.closest_point(near_e, pm);
            std::size_t opp_e = near_e;
            index.unsigned_dist(pm * 2.0 - touch, &opp_e);
            if (opp_e != near_e) {
                const Vec2 opp_touch = index.closest_point(opp_e, pm);
                const Vec2 cand = project_seg((touch + opp_touch) * 0.5);
                if (index.signed_dist(cand) >= target) return true;
                const Vec2 p0 = s0 + dseg * t0;
                const Vec2 p1 = s0 + dseg * t1;
                const double m0 = 0.5 * (norm(index.closest_point(near_e, p0) - p0) +
                                         norm(index.closest_point(opp_e, p0) - p0));
                const double m1 = 0.5 * (norm(index.closest_point(near_e, p1) - p1) +
                                         norm(index.closest_point(opp_e, p1) - p1));
                out_bound = std::min(out_bound, std::max(m0, m1));
            }
        }
        return false;
    };

    double root_b = 0.0;
    if (eval_interval(0.0, 1.0, root_b)) return true;
    if (root_b < target) return false;

    std::priority_queue<Interval> pq;
    pq.push({root_b, 0.0, 1.0});
    int evals = 0;
    while (!pq.empty() && evals < 96) {
        const Interval iv = pq.top();
        pq.pop();
        if (iv.bound < target) break;
        if ((iv.t1 - iv.t0) * seg_len <= 0.01) continue;
        const double tm = 0.5 * (iv.t0 + iv.t1);
        double b_lo = 0.0;
        ++evals;
        if (eval_interval(iv.t0, tm, b_lo)) return true;
        if (b_lo >= target) pq.push({b_lo, iv.t0, tm});
        double b_hi = 0.0;
        ++evals;
        if (eval_interval(tm, iv.t1, b_hi)) return true;
        if (b_hi >= target) pq.push({b_hi, tm, iv.t1});
    }
    return false;
}

ErodedIslandDecomp decompose_island_eroded(const GerberCopperIsland& isl, const BoundaryEdgeIndex& bidx,
                                           double erosion_r, bool include_eroded_interior = false) {
    ErodedIslandDecomp dec;
    if (isl.outer_um.size() < 3 || isl.bbox_um.empty()) return dec;

    // Exact mathematical fast path: erosion of a convex polygon without holes is convex
    // (always either 1 connected component or empty — it can never split across a sliver).
    if (!include_eroded_interior && isl.holes_um.empty() && is_convex_ccw_ring(isl.outer_um)) {
        Vec2 centroid{0.0, 0.0};
        for (const auto& p : isl.outer_um) {
            centroid.x += p.x;
            centroid.y += p.y;
        }
        centroid.x /= static_cast<double>(isl.outer_um.size());
        centroid.y /= static_cast<double>(isl.outer_um.size());
        if (bidx.signed_dist(centroid, 0) >= erosion_r - kTouchUm) {
            FabErodedIsland eisl;
            eisl.nominal_island_id = isl.id;
            eisl.layer_index = isl.layer_index;
            eisl.layer_name = isl.layer_name;
            eisl.outer_um = isl.outer_um;
            eisl.area_um2 = isl.area_um2;
            eisl.bbox_um = isl.bbox_um;
            dec.components.push_back(std::move(eisl));
            return dec;
        }
    }

    const double min_floor = std::min(1.0, std::max(0.25, erosion_r * 0.25));
    double min_cell = include_eroded_interior ? std::clamp(erosion_r / 9.0, min_floor, 5.0)
                                              : std::clamp(erosion_r / 5.0, min_floor, 9.0);
    const double raw_span = std::max(isl.bbox_um.x1 - isl.bbox_um.x0, isl.bbox_um.y1 - isl.bbox_um.y0);
    const double max_grid_steps = 16384.0;
    if (raw_span / min_cell > max_grid_steps) {
        min_cell = std::min(raw_span / max_grid_steps, std::max(erosion_r * 0.25, 4.0));
    }
    dec.min_cell = min_cell;
    dec.ox = isl.bbox_um.x0 - min_cell;
    dec.oy = isl.bbox_um.y0 - min_cell;

    const double span = raw_span + 2.0 * min_cell;
    std::int64_t root_step = 1;
    while (static_cast<double>(root_step) * min_cell < span && root_step < (1LL << 20)) {
        root_step <<= 1;
    }

    constexpr std::size_t kMaxLeavesPerIsland = 150000;
    const double eroded_refine_limit = std::max(min_cell * 2.0, erosion_r * 0.25);

    struct Node {
        std::int64_t ix0;
        std::int64_t iy0;
        std::int64_t step;
        int known_inside;
    };
    // Breadth-first level-by-level refinement so large multi-branch pours refine uniformly.
    std::vector<Node> cur_level;
    std::vector<Node> next_level;
    cur_level.push_back({0, 0, root_step, 0});

    while (!cur_level.empty()) {
        next_level.clear();
        const bool stop_for_budget = dec.leaves.size() + cur_level.size() * 4 >= kMaxLeavesPerIsland;
        for (const Node& cur : cur_level) {
            const double size = static_cast<double>(cur.step) * min_cell;
            const double half = 0.5 * size;
            const double half_diag = half * 1.4142135623730951;
            const Vec2 center{
                dec.ox + (static_cast<double>(cur.ix0) + 0.5 * static_cast<double>(cur.step)) * min_cell,
                dec.oy + (static_cast<double>(cur.iy0) + 0.5 * static_cast<double>(cur.step)) * min_cell};

            if (center.x + half < isl.bbox_um.x0 - kZeroGap || center.x - half > isl.bbox_um.x1 + kZeroGap ||
                center.y + half < isl.bbox_um.y0 - kZeroGap || center.y - half > isl.bbox_um.y1 + kZeroGap) {
                continue;
            }

            const double d = bidx.signed_dist(center, cur.known_inside);
            if (!include_eroded_interior) {
                if (d + half_diag < erosion_r - kTouchUm) continue;
            } else {
                if (d + half_diag <= 0.0) continue;
            }

            // Provably surviving everywhere inside this cell.
            if (d - half_diag >= erosion_r) {
                dec.leaves.push_back({cur.ix0, cur.iy0, cur.step, d, true, true});
                continue;
            }

            if (cur.step == 1 || stop_for_budget) {
                if (d >= erosion_r - kTouchUm) {
                    dec.leaves.push_back({cur.ix0, cur.iy0, cur.step, d, true, false});
                } else if (d + half_diag >= erosion_r - kTouchUm) {
                    const BottleneckPoint best =
                        max_dist_in_square(bidx, center, half, erosion_r, true, 0.01);
                    if (best.width_um >= 2.0 * (erosion_r - kTouchUm)) {
                        dec.leaves.push_back({cur.ix0, cur.iy0, cur.step, 0.5 * best.width_um, true, false});
                    } else if (include_eroded_interior && (d > 0.0 || best.width_um > 0.0)) {
                        dec.leaves.push_back({cur.ix0, cur.iy0, cur.step, std::max(d, 0.5 * best.width_um), false, false});
                    }
                } else if (include_eroded_interior && d > 0.0) {
                    dec.leaves.push_back({cur.ix0, cur.iy0, cur.step, d, false, false});
                }
                continue;
            }

            if (include_eroded_interior && d - half_diag > 0.0 && d + half_diag < erosion_r &&
                size <= eroded_refine_limit) {
                dec.leaves.push_back({cur.ix0, cur.iy0, cur.step, d, false, false});
                continue;
            }

            const int child_inside = (d > half_diag) ? 1 : (d < -half_diag ? -1 : 0);
            const std::int64_t hs = cur.step >> 1;
            next_level.push_back({cur.ix0, cur.iy0, hs, child_inside});
            next_level.push_back({cur.ix0 + hs, cur.iy0, hs, child_inside});
            next_level.push_back({cur.ix0, cur.iy0 + hs, hs, child_inside});
            next_level.push_back({cur.ix0 + hs, cur.iy0 + hs, hs, child_inside});
        }
        cur_level.swap(next_level);
    }

    const std::size_t nl = dec.leaves.size();
    if (nl == 0) return dec;

    // Sort leaves deterministically by (ix0, iy0, step).
    std::sort(dec.leaves.begin(), dec.leaves.end(), [](const QLeaf& a, const QLeaf& b) {
        if (a.ix0 != b.ix0) return a.ix0 < b.ix0;
        if (a.iy0 != b.iy0) return a.iy0 < b.iy0;
        return a.step < b.step;
    });

    // Build exact 4-connected leaf adjacency via vertical and horizontal edge sweeps.
    // For surviving connectivity, two non-strictly-surviving leaves connect only if their shared
    // boundary segment reaches erosion_r, preventing false merges across narrow gaps while
    // preserving every continuous path in {p : signed_dist(p) >= erosion_r}.
    dec.adj.assign(nl, {});
    dec.surviving_adj.assign(nl, {});
    struct EdgeSpan {
        std::int64_t coord;
        std::int64_t lo;
        std::int64_t hi;
        int leaf_idx;
        int side;  // 0 = high side (right/top), 1 = low side (left/bottom)
    };
    auto connect_axis = [&](bool vertical) {
        std::vector<EdgeSpan> spans;
        spans.reserve(nl * 2);
        for (std::size_t i = 0; i < nl; ++i) {
            const auto& lf = dec.leaves[i];
            if (vertical) {
                spans.push_back({lf.ix0 + lf.step, lf.iy0, lf.iy0 + lf.step, static_cast<int>(i), 0});
                spans.push_back({lf.ix0, lf.iy0, lf.iy0 + lf.step, static_cast<int>(i), 1});
            } else {
                spans.push_back({lf.iy0 + lf.step, lf.ix0, lf.ix0 + lf.step, static_cast<int>(i), 0});
                spans.push_back({lf.iy0, lf.ix0, lf.ix0 + lf.step, static_cast<int>(i), 1});
            }
        }
        std::sort(spans.begin(), spans.end(), [](const EdgeSpan& a, const EdgeSpan& b) {
            if (a.coord != b.coord) return a.coord < b.coord;
            if (a.side != b.side) return a.side < b.side;
            if (a.lo != b.lo) return a.lo < b.lo;
            return a.leaf_idx < b.leaf_idx;
        });

        std::size_t idx = 0;
        while (idx < spans.size()) {
            const std::int64_t coord = spans[idx].coord;
            std::size_t end_c = idx;
            while (end_c < spans.size() && spans[end_c].coord == coord) ++end_c;
            std::size_t mid = idx;
            while (mid < end_c && spans[mid].side == 0) ++mid;
            // Two-pointer sweep between side 0 [idx..mid) and side 1 [mid..end_c).
            std::size_t i0 = idx;
            std::size_t i1 = mid;
            while (i0 < mid && i1 < end_c) {
                const auto& a = spans[i0];
                const auto& b = spans[i1];
                if (a.hi <= b.lo) {
                    ++i0;
                } else if (b.hi <= a.lo) {
                    ++i1;
                } else {
                    const std::size_t ua = static_cast<std::size_t>(a.leaf_idx);
                    const std::size_t ub = static_cast<std::size_t>(b.leaf_idx);
                    dec.adj[ua].push_back(b.leaf_idx);
                    dec.adj[ub].push_back(a.leaf_idx);
                    if (dec.leaves[ua].surviving && dec.leaves[ub].surviving) {
                        bool surv_linked = dec.leaves[ua].strictly_surviving || dec.leaves[ub].strictly_surviving;
                        if (!surv_linked) {
                            const std::int64_t slo = std::max(a.lo, b.lo);
                            const std::int64_t shi = std::min(a.hi, b.hi);
                            const Vec2 p0 = vertical
                                                ? Vec2{dec.ox + static_cast<double>(coord) * dec.min_cell,
                                                       dec.oy + static_cast<double>(slo) * dec.min_cell}
                                                : Vec2{dec.ox + static_cast<double>(slo) * dec.min_cell,
                                                       dec.oy + static_cast<double>(coord) * dec.min_cell};
                            const Vec2 p1 = vertical
                                                ? Vec2{dec.ox + static_cast<double>(coord) * dec.min_cell,
                                                       dec.oy + static_cast<double>(shi) * dec.min_cell}
                                                : Vec2{dec.ox + static_cast<double>(shi) * dec.min_cell,
                                                       dec.oy + static_cast<double>(coord) * dec.min_cell};
                            surv_linked = segment_reaches_radius(bidx, p0, p1, erosion_r);
                        }
                        if (surv_linked) {
                            dec.surviving_adj[ua].push_back(b.leaf_idx);
                            dec.surviving_adj[ub].push_back(a.leaf_idx);
                        }
                    }
                    if (a.hi < b.hi) ++i0;
                    else if (b.hi < a.hi) ++i1;
                    else {
                        ++i0;
                        ++i1;
                    }
                }
            }
            idx = end_c;
        }
    };
    connect_axis(true);
    connect_axis(false);
    for (auto& nbrs : dec.adj) {
        std::sort(nbrs.begin(), nbrs.end());
        nbrs.erase(std::unique(nbrs.begin(), nbrs.end()), nbrs.end());
    }
    for (auto& nbrs : dec.surviving_adj) {
        std::sort(nbrs.begin(), nbrs.end());
        nbrs.erase(std::unique(nbrs.begin(), nbrs.end()), nbrs.end());
    }

    // Connected components of surviving leaves.
    dec.leaf_comp.assign(nl, -1);
    int comp_count = 0;
    std::vector<std::vector<int>> comp_members;
    for (std::size_t i = 0; i < nl; ++i) {
        if (!dec.leaves[i].surviving || dec.leaf_comp[i] >= 0) continue;
        const int cid = comp_count++;
        std::vector<int> members;
        std::vector<int> q;
        q.push_back(static_cast<int>(i));
        dec.leaf_comp[i] = cid;
        for (std::size_t qi = 0; qi < q.size(); ++qi) {
            const int u = q[qi];
            members.push_back(u);
            for (int v : dec.surviving_adj[static_cast<std::size_t>(u)]) {
                if (dec.leaves[static_cast<std::size_t>(v)].surviving &&
                    dec.leaf_comp[static_cast<std::size_t>(v)] < 0) {
                    dec.leaf_comp[static_cast<std::size_t>(v)] = cid;
                    q.push_back(v);
                }
            }
        }
        comp_members.push_back(std::move(members));
    }

    dec.components.reserve(comp_members.size());
    if (comp_members.size() == 1) {
        FabErodedIsland eisl;
        eisl.nominal_island_id = isl.id;
        eisl.layer_index = isl.layer_index;
        eisl.layer_name = isl.layer_name;
        eisl.outer_um = isl.outer_um;
        eisl.holes_um = isl.holes_um;
        eisl.area_um2 = isl.area_um2;
        eisl.bbox_um = isl.bbox_um;
        dec.components.push_back(std::move(eisl));
    } else {
        for (std::size_t ci = 0; ci < comp_members.size(); ++ci) {
            FabErodedIsland eisl;
            eisl.nominal_island_id = isl.id;
            eisl.layer_index = isl.layer_index;
            eisl.layer_name = isl.layer_name;
            extract_rectilinear_rings(dec.leaves, comp_members[ci], dec.ox, dec.oy, dec.min_cell,
                                      eisl.outer_um, eisl.holes_um, eisl.area_um2, eisl.bbox_um);
            dec.components.push_back(std::move(eisl));
        }
    }
    return dec;
}

// Measure local copper width at an interior bridge point using the tangent-circle method of item 373.
BottleneckPoint measure_bridge_width_at(const BoundaryEdgeIndex& bidx, Vec2 pt, double max_r) {
    std::size_t near_e = 0;
    const double sd = bidx.signed_dist(pt, 0, &near_e);
    const Vec2 touch = bidx.closest_point(near_e, pt);
    const Vec2 ed = bidx.edges[near_e].b - bidx.edges[near_e].a;
    const double elen = norm(ed);
    Vec2 dir = pt - touch;
    const double dlen = norm(dir);
    Vec2 normal{};
    if (dlen > 1e-9) {
        normal = dir * (1.0 / dlen);
    } else if (elen > 1e-9) {
        normal = Vec2{-ed.y, ed.x} * (1.0 / elen);
    } else {
        return {pt, std::max(0.0, 2.0 * sd)};
    }
    const TangentCircle tc = grow_tangent_circle(bidx, touch, normal, max_r);
    if (tc.r >= sd) return {tc.center, 2.0 * tc.r};
    return {pt, std::max(0.0, 2.0 * sd)};
}

// Map each surviving fine leaf to its enclosing coarse component ID in O(N log N)
// using the sorted coarse leaf array instead of per-leaf polygon scans.
std::vector<int> map_fine_leaves_to_coarse_comp(const ErodedIslandDecomp& coarse_dec,
                                                const ErodedIslandDecomp& fine) {
    const std::size_t nl = fine.leaves.size();
    std::vector<int> comp(nl, -1);
    if (coarse_dec.leaves.empty() || nl == 0) return comp;
    std::int64_t max_step = 1;
    for (const auto& cl : coarse_dec.leaves) max_step = std::max(max_step, cl.step);

    for (std::size_t i = 0; i < nl; ++i) {
        const auto& fl = fine.leaves[i];
        if (!fl.surviving) continue;
        const double wx = fine.ox + (static_cast<double>(fl.ix0) + 0.5 * static_cast<double>(fl.step)) * fine.min_cell;
        const double wy = fine.oy + (static_cast<double>(fl.iy0) + 0.5 * static_cast<double>(fl.step)) * fine.min_cell;
        const double cx = (wx - coarse_dec.ox) / coarse_dec.min_cell;
        const double cy = (wy - coarse_dec.oy) / coarse_dec.min_cell;
        const std::int64_t min_ix = static_cast<std::int64_t>(std::floor(cx)) - max_step;
        auto it = std::lower_bound(coarse_dec.leaves.begin(), coarse_dec.leaves.end(), min_ix,
                                   [](const QLeaf& lf, std::int64_t v) { return lf.ix0 < v; });
        for (; it != coarse_dec.leaves.end() && static_cast<double>(it->ix0) <= cx; ++it) {
            if (cx < static_cast<double>(it->ix0 + it->step) &&
                static_cast<double>(it->iy0) <= cy && cy < static_cast<double>(it->iy0 + it->step)) {
                const std::size_t idx = static_cast<std::size_t>(it - coarse_dec.leaves.begin());
                if (coarse_dec.leaves[idx].surviving) comp[i] = coarse_dec.leaf_comp[idx];
                break;
            }
        }
    }
    return comp;
}

struct SliverWidestTree {
    std::vector<int> parent;
    std::vector<int> goal_for_comp;
    std::vector<double> exact_r;
    std::vector<Vec2> exact_pt;
};

SliverWidestTree build_sliver_widest_tree(const BoundaryEdgeIndex& bidx, const ErodedIslandDecomp& fine,
                                          const std::vector<int>& fine_comp, int comp_a, std::size_t num_comps,
                                          const std::vector<std::uint8_t>& wanted_comp, double min_track_width_um,
                                          double effective_r) {
    const double max_r = 0.5 * min_track_width_um;
    const std::size_t nl = fine.leaves.size();
    SliverWidestTree tree;
    tree.parent.assign(nl, -1);
    tree.goal_for_comp.assign(num_comps, -1);
    tree.exact_r.assign(nl, -1.0);
    tree.exact_pt.resize(nl);

    std::size_t remaining_targets = 0;
    for (std::size_t c = 0; c < num_comps; ++c) {
        if (wanted_comp[c]) ++remaining_targets;
    }
    if (remaining_targets == 0 || nl == 0) return tree;

    auto leaf_center = [&](const QLeaf& lf) -> Vec2 {
        return {fine.ox + (static_cast<double>(lf.ix0) + 0.5 * static_cast<double>(lf.step)) * fine.min_cell,
                fine.oy + (static_cast<double>(lf.iy0) + 0.5 * static_cast<double>(lf.step)) * fine.min_cell};
    };

    auto leaf_exact_cap = [&](std::size_t idx) -> double {
        if (tree.exact_r[idx] >= 0.0) return tree.exact_r[idx];
        const auto& lf = fine.leaves[idx];
        const Vec2 c = leaf_center(lf);
        if (lf.surviving) {
            tree.exact_r[idx] = std::max(lf.dist_um, effective_r);
            tree.exact_pt[idx] = c;
            return tree.exact_r[idx];
        }
        const double half = 0.5 * static_cast<double>(lf.step) * fine.min_cell;
        const BottleneckPoint bp = max_dist_in_square(bidx, c, half, max_r, false, 0.05);
        tree.exact_r[idx] = 0.5 * bp.width_um;
        tree.exact_pt[idx] = bp.pos_um;
        return tree.exact_r[idx];
    };

    std::vector<double> cap(nl, -1.0);
    struct HeapEntry {
        double c;
        double local_d;
        int u;
        bool operator<(const HeapEntry& o) const {
            if (std::fabs(c - o.c) > 1e-9) return c < o.c;
            if (std::fabs(local_d - o.local_d) > 1e-9) return local_d < o.local_d;
            return u > o.u;
        }
    };
    std::priority_queue<HeapEntry> pq;
    for (std::size_t i = 0; i < nl; ++i) {
        if (fine.leaves[i].surviving && fine_comp[i] == comp_a) {
            const double cr = leaf_exact_cap(i);
            cap[i] = cr;
            pq.push({cr, cr, static_cast<int>(i)});
        }
    }

    while (!pq.empty() && remaining_targets > 0) {
        const auto cur = pq.top();
        pq.pop();
        if (cur.c < cap[static_cast<std::size_t>(cur.u)] - 1e-12) continue;
        const int fc = fine_comp[static_cast<std::size_t>(cur.u)];
        if (fc >= 0 && static_cast<std::size_t>(fc) < num_comps && wanted_comp[static_cast<std::size_t>(fc)] &&
            tree.goal_for_comp[static_cast<std::size_t>(fc)] < 0) {
            tree.goal_for_comp[static_cast<std::size_t>(fc)] = cur.u;
            if (--remaining_targets == 0) break;
        }
        for (int v : fine.adj[static_cast<std::size_t>(cur.u)]) {
            const double vd = leaf_exact_cap(static_cast<std::size_t>(v));
            const double nc = std::min(cur.c, vd);
            if (nc > cap[static_cast<std::size_t>(v)] + 1e-12) {
                cap[static_cast<std::size_t>(v)] = nc;
                tree.parent[static_cast<std::size_t>(v)] = cur.u;
                pq.push({nc, vd, v});
            }
        }
    }
    return tree;
}

BottleneckPoint locate_sliver_bottleneck(const BoundaryEdgeIndex& bidx, const ErodedIslandDecomp& coarse_dec,
                                         const ErodedIslandDecomp& fine, const SliverWidestTree& tree,
                                         int comp_a, int comp_b, double min_track_width_um, double effective_r) {
    const double max_r = 0.5 * min_track_width_um;
    const auto& ea = coarse_dec.components[static_cast<std::size_t>(comp_a)];
    const auto& eb = coarse_dec.components[static_cast<std::size_t>(comp_b)];

    const int goal = (comp_b >= 0 && static_cast<std::size_t>(comp_b) < tree.goal_for_comp.size())
                         ? tree.goal_for_comp[static_cast<std::size_t>(comp_b)]
                         : -1;

    if (goal >= 0) {
        std::vector<int> path;
        for (int u = goal; u >= 0; u = tree.parent[static_cast<std::size_t>(u)]) path.push_back(u);
        std::reverse(path.begin(), path.end());
        double min_d = std::numeric_limits<double>::infinity();
        for (int u : path) {
            const double d = tree.exact_r[static_cast<std::size_t>(u)];
            if (d < min_d) min_d = d;
        }
        if (min_d >= effective_r - kTouchUm) {
            return {tree.exact_pt[static_cast<std::size_t>(path[path.size() / 2])], 2.0 * min_d};
        }
        const double tie_tol = 0.25;
        std::vector<int> tied;
        for (int u : path) {
            if (!fine.leaves[static_cast<std::size_t>(u)].surviving &&
                tree.exact_r[static_cast<std::size_t>(u)] <= min_d + tie_tol) {
                tied.push_back(u);
            }
        }
        const int bot_u = tied.empty() ? path[path.size() / 2] : tied[tied.size() / 2];
        const Vec2 bot_pt = tree.exact_pt[static_cast<std::size_t>(bot_u)];
        return measure_bridge_width_at(bidx, bot_pt, max_r);
    }

    // Fallback for ultra-thin (< min_cell) slivers: sample segment between closest vertices.
    double best_d2 = std::numeric_limits<double>::infinity();
    Vec2 best_pa = ea.bbox_um.empty() ? Vec2{} : Vec2{0.5 * (ea.bbox_um.x0 + ea.bbox_um.x1),
                                                      0.5 * (ea.bbox_um.y0 + ea.bbox_um.y1)};
    Vec2 best_pb = eb.bbox_um.empty() ? Vec2{} : Vec2{0.5 * (eb.bbox_um.x0 + eb.bbox_um.x1),
                                                      0.5 * (eb.bbox_um.y0 + eb.bbox_um.y1)};
    for (const auto& pa : ea.outer_um) {
        for (const auto& pb : eb.outer_um) {
            const double dx = pa.x - pb.x;
            const double dy = pa.y - pb.y;
            const double d2 = dx * dx + dy * dy;
            if (d2 < best_d2) {
                best_d2 = d2;
                best_pa = pa;
                best_pb = pb;
            }
        }
    }
    const Vec2 mid = (best_pa + best_pb) * 0.5;
    double best_sd = std::max(0.0, bidx.signed_dist(mid, 0));
    Vec2 best_pt = mid;
    for (int k = 1; k < 32; ++k) {
        const double t = static_cast<double>(k) / 32.0;
        const Vec2 p = best_pa + (best_pb - best_pa) * t;
        const double d = bidx.signed_dist(p, 0);
        if (d > 0.0 && (best_sd <= 0.0 || d < best_sd)) {
            best_sd = d;
            best_pt = p;
        }
    }
    return measure_bridge_width_at(bidx, best_pt, max_r);
}

// The widest circle in an island, with a radius of at most goal_r. The search divides the box of the island into squares
// and ignores a square that cannot contain the center of a circle that is more than kStopUm larger. Thus it finds the
// widest place of each shape. With `only_goal` it only looks for a circle with the radius goal_r.
// For any two boundary segments, a circle inside the copper has radius at most the mean distance from its center to
// those segments. Distance to a segment is convex, so the maximum mean over a square occurs at a corner. Between the
// parallel sides of a track the mean is constant. This bound avoids subdividing the full length down to kStopUm.
BottleneckPoint widest_circle(const BoundaryEdgeIndex& index, double goal_r, bool only_goal, std::int64_t& square_count, BottleneckPoint start = {}) {
    constexpr double kStopUm = 0.05;
    struct Square {
        double bound, half;
        Vec2 center;
        bool operator<(const Square& other) const { return bound < other.bound; }
    };
    std::priority_queue<Square> squares;
    double best_r = 0.5 * start.width_um;
    Vec2 best_pos = start.pos_um;
    const auto try_center = [&](Vec2 center, std::size_t* nearest = nullptr) {
        const double r = index.signed_dist(center, 0, nearest);
        if (r > best_r) std::tie(best_r, best_pos) = std::tie(r, center);
        return r;
    };
    const auto corners = [](double half) {
        return std::array{Vec2{-half, -half}, Vec2{half, -half}, Vec2{-half, half}, Vec2{half, half}};
    };
    const auto add = [&](Vec2 center, double half) {
        ++square_count;
        std::size_t near = 0, opposite = 0;
        const double r = try_center(center, &near);
        const double bound = r + half * std::numbers::sqrt2;
        const auto useful = [&](double largest) { return largest > (only_goal ? goal_r : best_r + kStopUm); };
        if (!useful(bound)) return;
        if (r > 0.0) {
            const Vec2 touch = index.closest_point(near, center);
            // Reflect the nearest point across the center to look for the other side of a track.
            index.unsigned_dist(center * 2.0 - touch, &opposite);
            // Between two parallel sides, this is the center of the widest circle.
            if (only_goal) try_center((touch + index.closest_point(opposite, center)) * 0.5);
            double smallest = std::numeric_limits<double>::infinity(), largest = 0.0;
            for (const Vec2 step : corners(half)) {
                const Vec2 corner = center + step;
                const auto distance = [&](std::size_t ei) { return norm(index.closest_point(ei, corner) - corner); };
                const double mean = 0.5 * (distance(near) + distance(opposite));
                smallest = std::min(smallest, mean);
                largest = std::max(largest, mean);
            }
            // Keep the original sampling order at pointed ends. Pruning there within kStopUm can change the
            // reported width and position. For a measurement, prune only where the mean stays constant.
            if ((only_goal || largest - smallest <= kTouchUm) && !useful(largest)) return;
        }
        squares.push({bound, half, center});
    };
    const Box& box = index.island->bbox_um;
    add({0.5 * (box.x0 + box.x1), 0.5 * (box.y0 + box.y1)}, 0.5 * std::max(box.x1 - box.x0, box.y1 - box.y0));
    while (best_r < goal_r && !squares.empty() && squares.top().bound > best_r + kStopUm) {
        const Square square = squares.top();
        squares.pop();
        for (const Vec2 step : corners(0.5 * square.half)) add(square.center + step, 0.5 * square.half);
    }
    return {best_pos, 2.0 * std::min(best_r, goal_r)};
}

// The width of an island, at most min_track_width_um. It is the diameter of the widest circle, but a bend or a junction
// of two narrow tracks contains a circle that is wider than the tracks, up to 2 times. Thus an island that consists of
// narrow tracks has the width of the tracks, if no place is 2 times as wide.
// To measure a track, a circle touches an edge and grows until it touches another edge. This is exact at each angle.
// The edge is a side of a track if the circle has the same size at almost all its points, or along a constant-width
// parallel-facing sub-segment (as on short zigzag legs between 90-degree bends). In a pointed shape it has not.
BottleneckPoint island_width(const BoundaryEdgeIndex& index, double min_track_width_um, std::int64_t& square_count) {
    constexpr double kSameUm = 0.2;  // for the polygons that replace arcs
    struct Side {
        double r, length;
        Vec2 center;
    };
    const double max_r = 0.5 * min_track_width_um;
    // Most islands have a wide place, and the other steps are not necessary for them.
    if (const auto wide = widest_circle(index, min_track_width_um, true, square_count); wide.width_um >= 2.0 * min_track_width_um)
        return {wide.pos_um, min_track_width_um};
    const auto wider = [](const Side& a, const Side& b) { return a.r > b.r; };
    std::vector<Side> sides, circles, parallel_circles;
    BottleneckPoint largest;
    double total_um = 0.0, sides_um = 0.0;
    for (const auto& edge : index.edges) {
        const Vec2 d = edge.b - edge.a;
        const double length = norm(d);
        // The reader gives a counterclockwise outline and clockwise holes, thus the copper is on the left.
        const Vec2 normal = Vec2{-d.y, d.x} * (1.0 / length);
        const int n = std::max(5, static_cast<int>(length / max_r));
        circles.clear();
        parallel_circles.clear();
        for (int i = 1; i <= n; ++i) {
            const Vec2 from = edge.a + d * (static_cast<double>(i) / (n + 1));
            const TangentCircle tc = grow_tangent_circle(index, from, normal, max_r);
            circles.push_back({tc.r, length, tc.center});
            if (tc.r < max_r - kTouchUm && tc.parallel) {
                parallel_circles.push_back({tc.r, length, tc.center});
            }
        }
        std::stable_sort(circles.begin(), circles.end(), wider);
        if (2.0 * circles[0].r > largest.width_um) largest = {circles[0].center, 2.0 * circles[0].r};
        const Side& middle = circles[circles.size() / 2];
        const auto same = std::count_if(circles.begin(), circles.end(), [&](const Side& c) { return std::fabs(c.r - middle.r) <= kSameUm; });
        total_um += length;
        if (3 * same > 2 * n) {
            sides.push_back(middle);
            sides_um += length;
            continue;
        }
        if (!parallel_circles.empty()) {
            std::stable_sort(parallel_circles.begin(), parallel_circles.end(), wider);
            const Side& pm = parallel_circles[parallel_circles.size() / 2];
            bool confirmed =
                parallel_circles.size() >= 2 &&
                std::all_of(parallel_circles.begin(), parallel_circles.end(),
                            [&](const Side& c) { return std::fabs(c.r - pm.r) <= kSameUm; });
            if (!confirmed && parallel_circles.size() == 1) {
                const double probe_step = std::min(2.0, 0.1 * length);
                const Vec2 dir = d * (1.0 / length);
                const Vec2 from0 = pm.center - normal * pm.r;
                const double flat_tol = 1e-3 * probe_step + 1e-4;
                const TangentCircle c_plus = grow_tangent_circle(index, from0 + dir * probe_step, normal, max_r);
                const TangentCircle c_minus = grow_tangent_circle(index, from0 - dir * probe_step, normal, max_r);
                if ((c_plus.parallel && std::fabs(c_plus.r - pm.r) <= flat_tol) ||
                    (c_minus.parallel && std::fabs(c_minus.r - pm.r) <= flat_tol)) {
                    confirmed = true;
                }
            }
            if (confirmed) {
                sides.push_back(pm);
                sides_um += length;
            }
        }
    }
    if (sides_um < 0.5 * total_um) return widest_circle(index, max_r, false, square_count, largest);
    std::stable_sort(sides.begin(), sides.end(), wider);
    std::size_t widest = 0;
    for (double sum_um = sides[0].length; sum_um < std::min(max_r, 0.5 * sides_um);) sum_um += sides[++widest].length;
    const Side& track = sides[widest];
    if (track.r >= max_r) return {track.center, min_track_width_um};
    const auto place = widest_circle(index, std::max(2.0 * track.r, max_r), true, square_count);
    if (place.width_um >= std::max(4.0 * track.r, min_track_width_um)) return {place.pos_um, min_track_width_um};
    return {track.center, 2.0 * track.r};
}

// Find dead-end narrow branches protruding from an island that has surviving wide copper.
// A branch is reported only when its opposite sides form a parallel constant-width track narrower
// than min_track_width_um over a narrow length strictly greater than its width. Pointed corners,
// triangles, stars, and teardrops have converging sides and produce no finding.
std::vector<BottleneckPoint> find_narrow_branches(const GerberCopperIsland& isl, const BoundaryEdgeIndex& bidx,
                                                  double min_track_width_um, double effective_r) {
    std::vector<BottleneckPoint> findings;
    if (isl.outer_um.size() < 3 || bidx.edges.empty()) return findings;
    if (isl.holes_um.empty() && is_convex_ccw_ring(isl.outer_um)) return findings;

    constexpr double kSameUm = 0.2;
    constexpr double kLengthTolUm = 0.25;
    constexpr double kSlopeTol = 0.005;

    struct ChainPiece {
        std::size_t edge_idx = 0;
        double t0 = 0.0;
        double t1 = 0.0;
        bool narrow = false;
    };

    const auto fits_at = [&](Vec2 p, Vec2 n) -> bool {
        return bidx.signed_dist(p + n * effective_r) >= effective_r - kTouchUm;
    };

    for (const auto& [r_begin, r_end] : bidx.ring_ranges) {
        std::vector<ChainPiece> pieces;
        pieces.reserve(r_end - r_begin);
        const double coarse_step = std::max(4.0, 0.5 * effective_r);

        for (std::size_t ei = r_begin; ei < r_end; ++ei) {
            const auto& edge = bidx.edges[ei];
            const Vec2 ed = edge.b - edge.a;
            const double elen = norm(ed);
            if (elen <= 1e-6) continue;
            const Vec2 edir = ed * (1.0 / elen);
            const Vec2 normal = Vec2{-edir.y, edir.x};
            const double eps_end = std::min(0.05, 0.01 * elen);

            // Fast coarse test: skip edges that stay wide everywhere.
            const int m_coarse = std::max(2, static_cast<int>(std::ceil(elen / coarse_step)));
            std::vector<bool> coarse_narrow(static_cast<std::size_t>(m_coarse + 1), false);
            bool any_narrow = false;
            const auto sample_t = [&](int j) {
                return eps_end + (elen - 2.0 * eps_end) * (static_cast<double>(j) / static_cast<double>(m_coarse));
            };
            for (int j = 0; j <= m_coarse; ++j) {
                if (!fits_at(edge.a + edir * sample_t(j), normal)) {
                    coarse_narrow[static_cast<std::size_t>(j)] = true;
                    any_narrow = true;
                }
            }
            if (!any_narrow) {
                pieces.push_back({ei, 0.0, elen, false});
                continue;
            }

            // Refine narrow/wide transitions only where coarse samples flip.
            bool cur_narrow = coarse_narrow[0];
            double seg_t0 = 0.0;
            for (int j = 1; j <= m_coarse; ++j) {
                const bool is_n = coarse_narrow[static_cast<std::size_t>(j)];
                if (is_n != cur_narrow) {
                    double lo = sample_t(j - 1);
                    double hi = sample_t(j);
                    for (int it = 0; it < 10; ++it) {
                        const double mid = 0.5 * (lo + hi);
                        const bool mn = !fits_at(edge.a + edir * mid, normal);
                        if (mn == cur_narrow) lo = mid;
                        else hi = mid;
                    }
                    const double split_t = 0.5 * (lo + hi);
                    if (split_t > seg_t0 + 1e-6) pieces.push_back({ei, seg_t0, split_t, cur_narrow});
                    seg_t0 = split_t;
                    cur_narrow = is_n;
                }
            }
            if (elen > seg_t0 + 1e-6) pieces.push_back({ei, seg_t0, elen, cur_narrow});
        }

        if (pieces.empty()) continue;

        // Rotate pieces to start at a wide piece so no narrow chain wraps across index 0.
        std::size_t first_wide = pieces.size();
        for (std::size_t pi = 0; pi < pieces.size(); ++pi) {
            if (!pieces[pi].narrow) {
                first_wide = pi;
                break;
            }
        }
        if (first_wide < pieces.size() && first_wide > 0) {
            std::rotate(pieces.begin(), pieces.begin() + static_cast<std::ptrdiff_t>(first_wide), pieces.end());
        }

        // Partition into maximal contiguous narrow chains.
        std::size_t idx = 0;
        while (idx < pieces.size()) {
            if (!pieces[idx].narrow) {
                ++idx;
                continue;
            }
            std::size_t end_idx = idx;
            while (end_idx < pieces.size() && pieces[end_idx].narrow) ++end_idx;

            std::set<std::size_t> chain_edges;
            for (std::size_t k = idx; k < end_idx; ++k) chain_edges.insert(pieces[k].edge_idx);

            // Fast exact pre-filter: a chain can contain a parallel branch only if at least two
            // distinct edges in the chain have opposite inward normals within 2 * effective_r.
            // This skips 90-degree pad corners, triangles, stars, teardrops, and pointed pour corners.
            struct ChainEdgeInfo {
                std::size_t ei = 0;
                Vec2 normal{};
                Box bb;
            };
            std::vector<ChainEdgeInfo> ce_info;
            ce_info.reserve(chain_edges.size());
            for (std::size_t ei : chain_edges) {
                const auto& edge = bidx.edges[ei];
                const Vec2 ed = edge.b - edge.a;
                const double elen = norm(ed);
                if (elen <= 1e-6) continue;
                ce_info.push_back({ei, Vec2{-ed.y / elen, ed.x / elen}, edge.bb});
            }
            std::set<std::size_t> parallel_capable_edges;
            const double pair_margin = 2.0 * effective_r + 1.0;
            for (std::size_t a = 0; a < ce_info.size(); ++a) {
                for (std::size_t b = a + 1; b < ce_info.size(); ++b) {
                    if (dot(ce_info[a].normal, ce_info[b].normal) > kParallelDot) continue;
                    if (!boxes_within(ce_info[a].bb, ce_info[b].bb, pair_margin)) continue;
                    parallel_capable_edges.insert(ce_info[a].ei);
                    parallel_capable_edges.insert(ce_info[b].ei);
                }
            }
            if (parallel_capable_edges.empty()) {
                idx = end_idx;
                continue;
            }

            struct ParSeg {
                double length_um = 0.0;
                double width_um = 0.0;
                Vec2 mid_um{};
            };
            struct MedSample {
                Vec2 center{};
                double r = 0.0;
                bool parallel = false;
            };
            std::vector<ParSeg> par_segs;
            std::vector<MedSample> med_samples;

            for (std::size_t k = idx; k < end_idx; ++k) {
                const auto& pc = pieces[k];
                const auto& edge = bidx.edges[pc.edge_idx];
                const Vec2 ed = edge.b - edge.a;
                const double elen = norm(ed);
                const double plen = pc.t1 - pc.t0;
                if (elen <= 1e-6 || plen <= 1e-3) continue;
                const Vec2 edir = ed * (1.0 / elen);
                const Vec2 normal = Vec2{-edir.y, edir.x};

                const auto is_flat_parallel = [&](double t, TangentCircle& out_tc) -> bool {
                    out_tc = grow_tangent_circle(bidx, edge.a + edir * t, normal, effective_r);
                    if (out_tc.r <= kTouchUm || out_tc.r >= effective_r - kTouchUm) return false;
                    if (!out_tc.parallel || !chain_edges.contains(out_tc.opp_edge)) return false;
                    const double step = std::min(1.5, 0.25 * plen);
                    if (step <= 1e-3) return false;
                    const double t_other = (t + step <= pc.t1 - 1e-4) ? (t + step) : (t - step);
                    if (t_other < pc.t0 + 1e-4 || t_other > pc.t1 - 1e-4) return false;
                    const TangentCircle tc2 = grow_tangent_circle(bidx, edge.a + edir * t_other, normal, effective_r);
                    if (!tc2.parallel || !chain_edges.contains(tc2.opp_edge)) return false;
                    return std::fabs(tc2.r - out_tc.r) <= kSlopeTol * std::fabs(t_other - t) + 1e-3;
                };

                const bool edge_can_parallel = parallel_capable_edges.contains(pc.edge_idx);
                const double sample_step = edge_can_parallel
                                               ? std::max(1.5, std::min(3.5, 0.15 * effective_r))
                                               : std::max(4.0, 0.25 * effective_r);
                const int ns = std::clamp(static_cast<int>(std::ceil(plen / sample_step)), 4, 2000);
                const double margin = std::min(0.05, 0.02 * plen);

                std::vector<double> ts(static_cast<std::size_t>(ns + 1));
                std::vector<TangentCircle> tcs(static_cast<std::size_t>(ns + 1));
                std::vector<bool> ok(static_cast<std::size_t>(ns + 1), false);
                for (int si = 0; si <= ns; ++si) {
                    const double t = pc.t0 + margin + (plen - 2.0 * margin) * (static_cast<double>(si) / static_cast<double>(ns));
                    ts[static_cast<std::size_t>(si)] = t;
                    if (edge_can_parallel) {
                        ok[static_cast<std::size_t>(si)] = is_flat_parallel(t, tcs[static_cast<std::size_t>(si)]);
                    } else {
                        tcs[static_cast<std::size_t>(si)] =
                            grow_tangent_circle(bidx, edge.a + edir * t, normal, effective_r);
                    }
                }

                // Extract exact parallel sub-intervals and record ordered medial points.
                int si = 0;
                while (si <= ns) {
                    if (!ok[static_cast<std::size_t>(si)]) {
                        const auto& tc_np = tcs[static_cast<std::size_t>(si)];
                        if (tc_np.r > kTouchUm) med_samples.push_back({tc_np.center, tc_np.r, false});
                        ++si;
                        continue;
                    }
                    int sj = si;
                    while (sj + 1 <= ns && ok[static_cast<std::size_t>(sj + 1)] &&
                           std::fabs(tcs[static_cast<std::size_t>(sj + 1)].r - tcs[static_cast<std::size_t>(si)].r) <= kSameUm) {
                        ++sj;
                    }
                    const double r_ref = tcs[static_cast<std::size_t>((si + sj) / 2)].r;
                    const auto matches_ref = [&](double t) -> bool {
                        TangentCircle tmp;
                        return is_flat_parallel(t, tmp) && std::fabs(tmp.r - r_ref) <= kSameUm;
                    };

                    // Binary-search exact start boundary in [prev_t, ts[si]].
                    double u0 = ts[static_cast<std::size_t>(si)];
                    if (si == 0) {
                        u0 = pc.t0;
                    } else {
                        double lo = ts[static_cast<std::size_t>(si - 1)];
                        double hi = ts[static_cast<std::size_t>(si)];
                        for (int it = 0; it < 10; ++it) {
                            const double mid = 0.5 * (lo + hi);
                            if (matches_ref(mid)) hi = mid;
                            else lo = mid;
                        }
                        u0 = 0.5 * (lo + hi);
                    }
                    // Binary-search exact end boundary in [ts[sj], next_t].
                    double u1 = ts[static_cast<std::size_t>(sj)];
                    if (sj == ns) {
                        u1 = pc.t1;
                    } else {
                        double lo = ts[static_cast<std::size_t>(sj)];
                        double hi = ts[static_cast<std::size_t>(sj + 1)];
                        for (int it = 0; it < 10; ++it) {
                            const double mid = 0.5 * (lo + hi);
                            if (matches_ref(mid)) lo = mid;
                            else hi = mid;
                        }
                        u1 = 0.5 * (lo + hi);
                    }

                    const double seg_len = std::max(0.0, u1 - u0);
                    if (seg_len > 0.05) {
                        const Vec2 c0 = edge.a + edir * u0 + normal * r_ref;
                        const Vec2 c1 = edge.a + edir * u1 + normal * r_ref;
                        par_segs.push_back({seg_len, 2.0 * r_ref, (c0 + c1) * 0.5});
                        med_samples.push_back({c0, r_ref, true});
                        med_samples.push_back({c1, r_ref, true});
                    }
                    si = sj + 1;
                }
            }

            if (!par_segs.empty()) {
                // Representative branch width: length-weighted median across parallel segments.
                double total_par_len = 0.0;
                double longest_len = -1.0;
                Vec2 best_mid{};
                for (const auto& ps : par_segs) {
                    total_par_len += ps.length_um;
                    if (ps.length_um > longest_len) {
                        longest_len = ps.length_um;
                        best_mid = ps.mid_um;
                    }
                }
                std::vector<ParSeg> by_w = par_segs;
                std::stable_sort(by_w.begin(), by_w.end(),
                                 [](const ParSeg& a, const ParSeg& b) { return a.width_um < b.width_um; });
                double acc = 0.0;
                double branch_w = by_w.front().width_um;
                for (const auto& ps : by_w) {
                    acc += ps.length_um;
                    if (acc >= 0.5 * total_par_len) {
                        branch_w = ps.width_um;
                        break;
                    }
                }

                if (branch_w < min_track_width_um - kPolygonWidthErrorUm) {
                    const double par_spine_len = 0.5 * total_par_len;
                    const double r_min_spine = 0.5 * branch_w - kSameUm;
                    std::size_t first_par = med_samples.size();
                    std::size_t last_par = 0;
                    for (std::size_t mi = 0; mi < med_samples.size(); ++mi) {
                        if (med_samples[mi].parallel) {
                            if (first_par == med_samples.size()) first_par = mi;
                            last_par = mi;
                        }
                    }
                    double medial_poly_len = 0.0;
                    if (first_par < last_par) {
                        Vec2 prev_c = med_samples[first_par].center;
                        for (std::size_t mi = first_par + 1; mi <= last_par; ++mi) {
                            const auto& ms = med_samples[mi];
                            if (!ms.parallel && ms.r < r_min_spine) continue;
                            const double step_d = norm(ms.center - prev_c);
                            if (step_d >= 0.5 || mi == last_par) {
                                medial_poly_len += step_d;
                                prev_c = ms.center;
                            }
                        }
                    }
                    const double medial_spine_len = 0.5 * medial_poly_len;
                    const double narrow_length = std::max(par_spine_len, medial_spine_len) + 0.5 * branch_w;
                    if (narrow_length > branch_w + kLengthTolUm) {
                        findings.push_back({best_mid, branch_w});
                    }
                }
            }
            idx = end_idx;
        }
    }
    return findings;
}

// ---------------------------------------------------------------------------
// KiCad AST Helpers for Paste Layers and Via Tenting
// ---------------------------------------------------------------------------

struct PadExtraInfo {
    bool front_paste = false;
    bool back_paste = false;
    double drill_height_um = 0.0;  // second size of an oval hole; 0 for a round hole
    double corner_ratio = 0.25;    // roundrect_rratio
};

std::vector<std::vector<PadExtraInfo>> extract_pad_paste_info(const KiCadPcb& pcb) {
    std::vector<std::vector<PadExtraInfo>> out(pcb.footprints.size());
    std::size_t fp_idx = 0;
    for (const auto& item : pcb.root.items) {
        if (!item.is_list) continue;
        const std::string& h = item.head();
        if (h != "footprint" && h != "module") continue;
        if (fp_idx >= pcb.footprints.size()) break;
        const auto pad_nodes = item.find_all("pad");
        out[fp_idx].resize(pcb.footprints[fp_idx].pads.size());
        std::size_t pi = 0;
        for (const auto* padn : pad_nodes) {
            if (padn->size() < 4) continue;
            if (pi >= out[fp_idx].size()) break;
            if (const auto* ls = padn->find("layers")) {
                for (std::size_t k = 1; k < ls->size(); ++k) {
                    if (ls->items[k].is_list) continue;
                    const std::string& ln = ls->items[k].atom;
                    if (ln == "F.Paste") out[fp_idx][pi].front_paste = true;
                    else if (ln == "B.Paste") out[fp_idx][pi].back_paste = true;
                    else if (ln == "*.Paste" || ln == "F&B.Paste") {
                        out[fp_idx][pi].front_paste = true;
                        out[fp_idx][pi].back_paste = true;
                    }
                }
            }
            if (const auto* drill = padn->find("drill"); drill && drill->size() >= 4 && drill->atom_at(1) == "oval" &&
                                                         !drill->items[3].is_list)
                out[fp_idx][pi].drill_height_um = drill->number_at(3) * 1000.0;
            if (const auto* ratio = padn->find("roundrect_rratio"); ratio && ratio->size() >= 2)
                out[fp_idx][pi].corner_ratio = std::clamp(ratio->number_at(1), 0.0, 0.5);
            ++pi;
        }
        ++fp_idx;
    }
    return out;
}

// The smallest distance from the line a-b to the outline of the shape. Negative if an end is out of the shape.
double depth_in_shape(const Shape& shape, Vec2 a, Vec2 b) {
    if (shape.kind != Shape::Kind::Polygon) {
        const Vec2 end = shape.kind == Shape::Kind::Circle ? shape.a : shape.b;
        return shape.r - std::max(dist_point_segment(a, shape.a, end), dist_point_segment(b, shape.a, end));
    }
    double line = std::numeric_limits<double>::infinity(), out_a = line, out_b = line;
    for (std::size_t i = 0; i < shape.pts.size(); ++i) {
        const Vec2 p = shape.pts[i], q = shape.pts[(i + 1) % shape.pts.size()];
        line = std::min(line, dist_segment_segment(a, b, p, q));
        out_a = std::min(out_a, dist_point_segment(a, p, q));
        out_b = std::min(out_b, dist_point_segment(b, p, q));
    }
    const bool in_a = point_in_polygon(a, shape.pts), in_b = point_in_polygon(b, shape.pts);
    if (in_a && in_b) return line;
    return -std::max(in_a ? 0.0 : out_a, in_b ? 0.0 : out_b);
}

struct PadRing {
    double width_um = 0.0;
    bool exact = true;  // false: the ring can be wider, because the pad has more than one shape
};

// The hole of a pad: a circle or a slot.
Shape pad_hole(const KiCadPad& pad, const PadExtraInfo& extra) {
    const double w = pad.drill_um, h = extra.drill_height_um > 0.0 ? extra.drill_height_um : w;
    if (w == h) return Shape::circle(pad.position_um, 0.5 * w);
    const double half = 0.5 * std::abs(w - h);
    // KiCad has a Y-down frame, and a positive angle turns the pad counterclockwise on the screen.
    const double angle = pad.rotation_deg * std::acos(-1.0) / 180.0, c = std::cos(angle), s = std::sin(angle);
    const Vec2 axis = w > h ? Vec2{half * c, -half * s} : Vec2{half * s, half * c};
    return Shape::capsule(pad.position_um - axis, pad.position_um + axis, 0.5 * std::min(w, h));
}

// The smallest copper width round the hole of a pad.
PadRing pad_ring(const KiCadPad& pad, const PadExtraInfo& extra, const std::vector<Shape>& copper) {
    const Shape hole = pad_hole(pad, extra);
    const Vec2 a = hole.a, b = hole.kind == Shape::Kind::Circle ? hole.a : hole.b;
    const double hole_r = hole.r;
    if (pad.pad_shape == "roundrect") {
        // The pad is a smaller rectangle that grows by the corner radius on each side.
        const double r = extra.corner_ratio * std::min(pad.size_um.x, pad.size_um.y);
        KiCadPad inner = pad;
        inner.pad_shape = "rect";
        inner.size_um = {pad.size_um.x - 2.0 * r, pad.size_um.y - 2.0 * r};
        const Shape rect = inner.copper_shape_world();
        return {r + std::min(depth_in_shape(rect, a, a), depth_in_shape(rect, b, b)) - hole_r, true};
    }
    double depth = -std::numeric_limits<double>::infinity();
    for (const Shape& shape : copper) depth = std::max(depth, depth_in_shape(shape, a, b));
    return {depth - hole_r, copper.size() == 1};
}

// ---------------------------------------------------------------------------
// Shared JSON Helpers
// ---------------------------------------------------------------------------

void write_json_str(std::ostringstream& o, std::string_view s) {
    o << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (c < 0x20) {
                    o << "\\u00" << "0123456789abcdef"[c >> 4] << "0123456789abcdef"[c & 0xf];
                } else {
                    o << static_cast<char>(c);
                }
                break;
        }
    }
    o << '"';
}

void write_json_num(std::ostringstream& o, double v, int prec = 4) {
    if (!std::isfinite(v)) {
        o << "null";
        return;
    }
    if (std::fabs(v) < 1e-12) v = 0.0;
    o << std::fixed << std::setprecision(prec) << v;
}

void write_json_box(std::ostringstream& o, const Box& b) {
    if (b.empty()) {
        o << "null";
        return;
    }
    o << '[';
    write_json_num(o, b.x0);
    o << ',';
    write_json_num(o, b.y0);
    o << ',';
    write_json_num(o, b.x1);
    o << ',';
    write_json_num(o, b.y1);
    o << ']';
}

void write_json_ring(std::ostringstream& o, const std::vector<Vec2>& ring) {
    o << '[';
    for (std::size_t i = 0; i < ring.size(); ++i) {
        if (i) o << ',';
        o << '[';
        write_json_num(o, ring[i].x);
        o << ',';
        write_json_num(o, ring[i].y);
        o << ']';
    }
    o << ']';
}

void write_json_int_vec(std::ostringstream& o, const std::vector<int>& vals) {
    o << '[';
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i) o << ',';
        o << vals[i];
    }
    o << ']';
}

bool spans_overlap_layers(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    if (a.empty() || b.empty()) return true;
    for (const auto& la : a) {
        for (const auto& lb : b) {
            if (la == lb) return true;
        }
    }
    return false;
}

void sort_findings(FabProfileAuditReport& report) {
    std::sort(report.hard_limit_findings.begin(), report.hard_limit_findings.end(),
              [](const FabLimitFinding& a, const FabLimitFinding& b) {
                  return std::tie(a.code, a.layer, a.x_um, a.y_um, a.subject, a.other, a.measured_um) <
                         std::tie(b.code, b.layer, b.x_um, b.y_um, b.subject, b.other, b.measured_um);
              });
    std::sort(report.surcharge_findings.begin(), report.surcharge_findings.end(),
              [](const FabSurchargeFinding& a, const FabSurchargeFinding& b) {
                  return std::tie(a.code, a.layer, a.x_um, a.y_um, a.subject, a.overlap_target) <
                         std::tie(b.code, b.layer, b.x_um, b.y_um, b.subject, b.overlap_target);
              });
    std::sort(report.via_protection_findings.begin(), report.via_protection_findings.end(),
              [](const FabViaProtectionFinding& a, const FabViaProtectionFinding& b) {
                  return std::tie(a.code, a.x_um, a.y_um, a.subject, a.type, a.overlap_target) <
                         std::tie(b.code, b.x_um, b.y_um, b.subject, b.type, b.overlap_target);
              });
}

bool check_small_via_surcharge(double drill_um, double pad_um, const FabCapabilityProfile& profile) {
    if (!(drill_um > 0.0)) return false;
    if (profile.small_via_drill_surcharge_um > 0.0 &&
        drill_um < profile.small_via_drill_surcharge_um - kGeomEpsUm) {
        return true;
    }
    if (profile.small_via_mid_drill_max_um > 0.0 && profile.small_via_mid_pad_min_um > 0.0 &&
        drill_um <= profile.small_via_mid_drill_max_um + kGeomEpsUm && pad_um > 0.0 &&
        pad_um < profile.small_via_mid_pad_min_um - kGeomEpsUm) {
        return true;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// 1. Width-Eroded Physical Gerber Connectivity
// ---------------------------------------------------------------------------

std::vector<double> detail::island_edge_distances(const GerberCopperIsland& island, const std::vector<Vec2>& points) {
    const BoundaryEdgeIndex index(island);
    std::vector<double> out;
    out.reserve(points.size());
    for (const Vec2 p : points) out.push_back(index.unsigned_dist(p));
    return out;
}

static FabErodedConnectivityReport erode_copper(const GerberReadResult& res, double min_track_width_um,
                                               const GerberPhysicalConnectivity& nominal) {
    FabErodedConnectivityReport out;
    out.min_track_width_um = std::max(0.0, min_track_width_um);
    out.erosion_radius_um = 0.5 * out.min_track_width_um;

    std::vector<int> nominal_island_group(res.islands.size(), -1);
    for (const auto& g : nominal.physical_groups) {
        for (int iid : g.island_ids) {
            if (iid >= 0 && static_cast<std::size_t>(iid) < nominal_island_group.size()) {
                nominal_island_group[static_cast<std::size_t>(iid)] = g.id;
            }
        }
    }

    if (out.erosion_radius_um <= 1e-6) {
        // Zero erosion radius: mirror nominal islands and groups directly.
        out.eroded_islands.reserve(res.islands.size());
        for (std::size_t i = 0; i < res.islands.size(); ++i) {
            const auto& isl = res.islands[i];
            FabErodedIsland ei;
            ei.id = static_cast<int>(i);
            ei.nominal_island_id = isl.id;
            ei.eroded_group_id = nominal_island_group[i];
            ei.layer_index = isl.layer_index;
            ei.layer_name = isl.layer_name;
            ei.outer_um = isl.outer_um;
            ei.holes_um = isl.holes_um;
            ei.area_um2 = isl.area_um2;
            ei.bbox_um = isl.bbox_um;
            out.eroded_islands.push_back(std::move(ei));
        }
        out.eroded_groups.reserve(nominal.physical_groups.size());
        for (const auto& g : nominal.physical_groups) {
            FabErodedGroup eg;
            eg.id = g.id;
            eg.eroded_island_ids = g.island_ids;
            eg.nominal_island_ids = g.island_ids;
            eg.hole_indices = g.hole_indices;
            eg.layer_indices = g.layer_indices;
            eg.total_area_um2 = g.total_area_um2;
            eg.bbox_um = g.bbox_um;
            out.eroded_groups.push_back(std::move(eg));
        }
        return out;
    }

    // Effective erosion radius accounts for the <= 0.2 um per-side circle polygonization error
    // so that tracks at the limit survive while tracks below min_track_width_um - kPolygonWidthErrorUm break.
    const double effective_r =
        out.min_track_width_um > kPolygonWidthErrorUm
            ? 0.5 * (out.min_track_width_um - kPolygonWidthErrorUm)
            : out.erosion_radius_um;

    // Build boundary edge indices and decompose every nominal copper island under erosion.
    std::vector<BoundaryEdgeIndex> indices;
    indices.reserve(res.islands.size());
    for (const auto& isl : res.islands) indices.emplace_back(isl);

    std::vector<ErodedIslandDecomp> decomps(res.islands.size());
    std::vector<std::vector<int>> nominal_to_eroded_ids(res.islands.size());
    for (std::size_t ii = 0; ii < res.islands.size(); ++ii) {
        decomps[ii] = decompose_island_eroded(res.islands[ii], indices[ii], effective_r);
        // Only split islands need the coarse leaves for a later width check.
        decomps[ii].adj.clear();
        decomps[ii].surviving_adj.clear();
        for (auto& comp : decomps[ii].components) {
            comp.id = static_cast<int>(out.eroded_islands.size());
            nominal_to_eroded_ids[ii].push_back(comp.id);
            out.eroded_islands.push_back(comp);
        }
        if (decomps[ii].components.size() < 2) decomps[ii] = {};
    }

    const std::size_t ne = out.eroded_islands.size();
    std::vector<int> dsu(ne);
    std::iota(dsu.begin(), dsu.end(), 0);
    auto dsu_find = [&](auto& self, int x) -> int {
        return dsu[static_cast<std::size_t>(x)] == x
                   ? x
                   : dsu[static_cast<std::size_t>(x)] = self(self, dsu[static_cast<std::size_t>(x)]);
    };
    auto dsu_unite = [&](int a, int b) {
        a = dsu_find(dsu_find, a);
        b = dsu_find(dsu_find, b);
        if (a != b) dsu[static_cast<std::size_t>(a)] = b;
    };

    // Cross-layer joins via plated drills touching surviving eroded copper ONLY.
    // Never consult expected net names or X2/X3 net labels.
    std::vector<std::vector<int>> hole_eroded_hits(res.holes.size());
    if (nominal.file_registration_ok) {
        const detail::GerberBoxIndex eroded_boxes(ne, [&](auto i) { return out.eroded_islands[i].bbox_um; });
        std::vector<detail::GerberBoxIndex> cutouts;
        cutouts.reserve(ne);
        for (const auto& island : out.eroded_islands) {
            cutouts.emplace_back(island.holes_um.size(), [&](auto i) {
                Box box;
                for (const auto p : island.holes_um[i]) box.add(p);
                return box;
            });
        }
        for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
            const auto& h = res.holes[hi];
            if (h.plating != GerberDrillPlating::Plated) continue;
            if (h.span_from < 0 || h.span_to < h.span_from) continue;
            const Box hbox = h.shape().bbox();
            for (const auto ei : eroded_boxes.query(hbox, kZeroGap)) {
                const auto& eisl = out.eroded_islands[ei];
                if (eisl.layer_index < h.span_from || eisl.layer_index > h.span_to) continue;
                if (hole_touches_eroded_island(h, hbox, eisl, cutouts[ei])) {
                    hole_eroded_hits[hi].push_back(static_cast<int>(ei));
                }
            }
            for (std::size_t k = 1; k < hole_eroded_hits[hi].size(); ++k) {
                dsu_unite(hole_eroded_hits[hi][0], hole_eroded_hits[hi][k]);
            }
        }
    }

    std::map<int, std::vector<int>> group_members;
    for (std::size_t ei = 0; ei < ne; ++ei) {
        group_members[dsu_find(dsu_find, static_cast<int>(ei))].push_back(static_cast<int>(ei));
    }

    std::map<int, std::vector<int>> group_holes;
    for (std::size_t hi = 0; hi < hole_eroded_hits.size(); ++hi) {
        const auto& hits = hole_eroded_hits[hi];
        if (!hits.empty()) group_holes[dsu_find(dsu_find, hits.front())].push_back(static_cast<int>(hi));
    }
    std::vector<FabErodedGroup> groups;
    groups.reserve(group_members.size());
    for (auto& [root, members] : group_members) {
        FabErodedGroup g;
        g.eroded_island_ids = members;
        std::set<int> nom_set;
        std::set<int> layer_set;
        for (int eid : members) {
            const auto& eisl = out.eroded_islands[static_cast<std::size_t>(eid)];
            nom_set.insert(eisl.nominal_island_id);
            layer_set.insert(eisl.layer_index);
            g.total_area_um2 += eisl.area_um2;
            g.bbox_um.add(eisl.bbox_um);
        }
        if (auto it = group_holes.find(root); it != group_holes.end()) g.hole_indices = std::move(it->second);
        g.nominal_island_ids.assign(nom_set.begin(), nom_set.end());
        g.layer_indices.assign(layer_set.begin(), layer_set.end());
        groups.push_back(std::move(g));
    }

    std::sort(groups.begin(), groups.end(), [](const FabErodedGroup& a, const FabErodedGroup& b) {
        const int la = a.layer_indices.empty() ? -1 : a.layer_indices.front();
        const int lb = b.layer_indices.empty() ? -1 : b.layer_indices.front();
        if (la != lb) return la < lb;
        if (std::fabs(a.bbox_um.x0 - b.bbox_um.x0) > kGeomEpsUm) return a.bbox_um.x0 < b.bbox_um.x0;
        if (std::fabs(a.bbox_um.y0 - b.bbox_um.y0) > kGeomEpsUm) return a.bbox_um.y0 < b.bbox_um.y0;
        return a.total_area_um2 > b.total_area_um2;
    });
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        groups[gi].id = static_cast<int>(gi);
        for (int eid : groups[gi].eroded_island_ids) {
            out.eroded_islands[static_cast<std::size_t>(eid)].eroded_group_id = static_cast<int>(gi);
        }
    }
    out.eroded_groups = std::move(groups);

    // Find nominal islands that are too narrow, that split into disconnected eroded physical groups,
    // or that carry a narrow branch whose narrow length exceeds its width.
    for (std::size_t ii = 0; ii < res.islands.size(); ++ii) {
        const auto& eids = nominal_to_eroded_ids[ii];
        const BottleneckPoint width = island_width(indices[ii], out.min_track_width_um, out.width_check_squares);
        if (width.width_um < out.min_track_width_um - kPolygonWidthErrorUm) {
            FabSliverFinding sf;
            sf.code = fab_finding_code_name(FabFindingCode::BelowMinTrackWidth);
            sf.layer = res.islands[ii].layer_name;
            sf.layer_index = res.islands[ii].layer_index;
            sf.x_um = width.pos_um.x;
            sf.y_um = width.pos_um.y;
            sf.measured_width_um = width.width_um;
            sf.min_track_width_um = out.min_track_width_um;
            sf.nominal_island_id = res.islands[ii].id;
            sf.nominal_group_id = nominal_island_group[ii];
            std::ostringstream msg;
            msg.imbue(std::locale::classic());
            msg << std::fixed << std::setprecision(1) << "Nominal copper island " << sf.nominal_island_id
                << " on " << sf.layer << " is too narrow (measured width " << sf.measured_width_um
                << " um < min_track_width " << sf.min_track_width_um << " um)";
            sf.message = msg.str();
            out.sliver_findings.push_back(std::move(sf));
            continue;
        }
        if (eids.size() >= 2) {
            // Group local components of this nominal island by their final eroded_group_id.
            std::map<int, int> group_to_first_comp;
            for (std::size_t ci = 0; ci < eids.size(); ++ci) {
                const int gid = out.eroded_islands[static_cast<std::size_t>(eids[ci])].eroded_group_id;
                group_to_first_comp.try_emplace(gid, static_cast<int>(ci));
            }
            if (group_to_first_comp.size() >= 2) {
                std::vector<std::pair<int, int>> group_comps(group_to_first_comp.begin(), group_to_first_comp.end());
                // Phase 2: build the fine BFS quadtree and single-source widest-path tree ONCE per split island.
                const ErodedIslandDecomp fine = decompose_island_eroded(res.islands[ii], indices[ii], effective_r, true);
                const std::vector<int> fine_comp = map_fine_leaves_to_coarse_comp(decomps[ii], fine);
                const int ga = group_comps[0].first;
                const int ca = group_comps[0].second;
                std::vector<std::uint8_t> wanted_comp(decomps[ii].components.size(), 0u);
                for (std::size_t k = 1; k < group_comps.size(); ++k) {
                    const int cb = group_comps[k].second;
                    if (cb >= 0 && static_cast<std::size_t>(cb) < wanted_comp.size()) {
                        wanted_comp[static_cast<std::size_t>(cb)] = 1u;
                    }
                }
                const SliverWidestTree tree =
                    build_sliver_widest_tree(indices[ii], fine, fine_comp, ca, decomps[ii].components.size(),
                                             wanted_comp, out.min_track_width_um, effective_r);
                // Report one fragile_sliver_connection per disconnected eroded-group split on this island.
                for (std::size_t k = 1; k < group_comps.size(); ++k) {
                    const int gb = group_comps[k].first;
                    const int cb = group_comps[k].second;
                    const BottleneckPoint bn =
                        locate_sliver_bottleneck(indices[ii], decomps[ii], fine, tree, ca, cb,
                                                 out.min_track_width_um, effective_r);
                    if (bn.width_um >= out.min_track_width_um - kPolygonWidthErrorUm) continue;
                    FabSliverFinding sf;
                    sf.code = fab_finding_code_name(FabFindingCode::FragileSliverConnection);
                    sf.layer = res.islands[ii].layer_name;
                    sf.layer_index = res.islands[ii].layer_index;
                    sf.x_um = bn.pos_um.x;
                    sf.y_um = bn.pos_um.y;
                    sf.measured_width_um = bn.width_um;
                    sf.min_track_width_um = out.min_track_width_um;
                    sf.nominal_island_id = res.islands[ii].id;
                    sf.nominal_group_id = nominal_island_group[ii];
                    sf.eroded_group_a = std::min(ga, gb);
                    sf.eroded_group_b = std::max(ga, gb);
                    std::ostringstream msg;
                    msg.imbue(std::locale::classic());
                    msg << std::fixed << std::setprecision(1) << "Nominal copper island " << sf.nominal_island_id
                        << " on " << sf.layer << " disconnects under " << out.erosion_radius_um
                        << " um erosion (measured sliver width " << sf.measured_width_um << " um < min_track_width "
                        << sf.min_track_width_um << " um)";
                    sf.message = msg.str();
                    out.sliver_findings.push_back(std::move(sf));
                }
            }
        }

        if (!eids.empty()) {
            const auto branches = find_narrow_branches(res.islands[ii], indices[ii], out.min_track_width_um, effective_r);
            for (const auto& br : branches) {
                FabSliverFinding sf;
                sf.code = fab_finding_code_name(FabFindingCode::FragileSliverConnection);
                sf.layer = res.islands[ii].layer_name;
                sf.layer_index = res.islands[ii].layer_index;
                sf.x_um = br.pos_um.x;
                sf.y_um = br.pos_um.y;
                sf.measured_width_um = br.width_um;
                sf.min_track_width_um = out.min_track_width_um;
                sf.nominal_island_id = res.islands[ii].id;
                sf.nominal_group_id = nominal_island_group[ii];
                std::ostringstream msg;
                msg.imbue(std::locale::classic());
                msg << std::fixed << std::setprecision(1) << "Nominal copper island " << sf.nominal_island_id
                    << " on " << sf.layer << " has a narrow branch (measured width " << sf.measured_width_um
                    << " um < min_track_width " << sf.min_track_width_um << " um)";
                sf.message = msg.str();
                out.sliver_findings.push_back(std::move(sf));
            }
        }
    }

    std::sort(out.sliver_findings.begin(), out.sliver_findings.end(),
              [](const FabSliverFinding& a, const FabSliverFinding& b) {
                  return std::tie(a.layer_index, a.x_um, a.y_um, a.nominal_island_id, a.eroded_group_a,
                                  a.eroded_group_b) <
                         std::tie(b.layer_index, b.x_um, b.y_um, b.nominal_island_id, b.eroded_group_a,
                                  b.eroded_group_b);
              });
    return out;
}

FabErodedConnectivityReport evaluate_gerber_eroded_connectivity(const GerberReadResult& res,
                                                                double min_track_width_um) {
    return erode_copper(res, min_track_width_um, build_gerber_physical_connectivity(res));
}

namespace {

bool check_surface_width(FabProfileAuditReport& report) {
    const auto& profile = report.profile;
    if (!profile.min_surface_pad_width_um) return false;
    if (valid_limit_date(profile.effective_date) && *profile.min_surface_pad_width_um > 0 &&
        std::isfinite(*profile.min_surface_pad_width_um) && profile.limit_confirmed("min_surface_pad_width"))
        return true;
    report.limits_not_checked.push_back({"min_surface_pad_width", false, 0, "No confirmed dated surface-pad limit"});
    return false;
}

void surface_width(FabProfileAuditReport& report, double width, Vec2 pos, const std::string& layer,
                   const std::string& subject) {
    if (!(width > 0)) {
        report.limits_not_checked.push_back({"min_surface_pad_width", false, 1, "Cannot measure " + subject});
        return;
    }
    const double limit = *report.profile.min_surface_pad_width_um;
    if (width >= limit - kGeomEpsUm) return;
    FabLimitFinding finding;
    finding.code = fab_finding_code_name(FabFindingCode::BelowMinSurfacePadWidth);
    finding.layer = layer;
    finding.x_um = pos.x;
    finding.y_um = pos.y;
    finding.measured_um = width;
    finding.limit_um = limit;
    finding.subject = subject;
    finding.message = "Surface pad width below profile limit";
    report.hard_limit_findings.push_back(std::move(finding));
}

// The minimum caliper width of a convex flash occurs normal to one of its
// edges. Do not use a world-axis box for a rotated pad or infer a width for
// cutouts, concave shapes or complex macros.
double flash_width(const Shape& shape) {
    if (!shape.holes.empty()) return 0;
    if (shape.kind != Shape::Kind::Polygon) return 2 * shape.r;
    const auto& p = shape.pts;
    if (p.size() < 3 || p.size() > 256) return 0;
    double width = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec2 edge = p[(i + 1) % p.size()] - p[i];
        const double length = norm(edge);
        if (!(length > 0)) return 0;
        double lo = 0, hi = 0;
        for (const auto v : p) {
            const double d = cross(edge, v - p[i]) / length;
            lo = std::min(lo, d);
            hi = std::max(hi, d);
        }
        if (lo < -kGeomEpsUm && hi > kGeomEpsUm) return 0;
        width = std::min(width, hi - lo);
    }
    return width;
}

}  // namespace

// ---------------------------------------------------------------------------
// 2. Native KiCad Board Hole-Class and Surcharge Audit
// ---------------------------------------------------------------------------

FabProfileAuditReport audit_board_fab_profile(const KiCadPcb& pcb) {
    return audit_board_fab_profile(pcb, default_fab_capability_profile(static_cast<int>(pcb.copper_layer_names().size())));
}

FabProfileAuditReport audit_board_fab_profile(const KiCadPcb& pcb, const FabCapabilityProfile& profile) {
    FabProfileAuditReport report;
    report.profile = profile;
    detail::check_fab_conditions(pcb, report);
    if (report.layer_mismatch) return report;
    const bool check_via_prot = !(profile.is_user_supplied() && profile.via_protection_types.empty());
    report.via_protection_checked = check_via_prot;
    if (!check_via_prot) {
        report.limits_not_checked.push_back({"via_protection", false, 0, "The profile gives no value"});
    }

    const bool measure_surface = check_surface_width(report);
    const auto pad_paste = extract_pad_paste_info(pcb);
    const auto all_copper_layers = pcb.copper_layer_names();
    const auto pad_copper = detail::exact_pad_geometry(pcb);
    const bool layer_limits = profile.has_ring_and_drill_limits(static_cast<int>(all_copper_layers.size()));
    int unknown_rings = 0;

    struct BoardHole {
        FabHoleClass kind = FabHoleClass::Pth;
        Vec2 pos_um{};
        double drill_um = 0.0;
        Shape hole;
        double pad_um = 0.0;
        std::string net_name;
        std::string subject;
        std::vector<std::string> span_layers;
        std::size_t fp_idx = std::numeric_limits<std::size_t>::max();
        std::size_t pad_idx = std::numeric_limits<std::size_t>::max();
        std::size_t via_idx = std::numeric_limits<std::size_t>::max();
    };

    std::vector<BoardHole> holes;
    std::map<std::string, std::pair<const KiCadVia*, int>> unconfirmed_types;  // first via and count
    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const auto& fp = pcb.footprints[fi];
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const auto& pad = fp.pads[pi];
            if (measure_surface && pad.pad_type == "smd" && (pad.on_layer("F.Cu") || pad.on_layer("B.Cu"))) {
                const bool standard = pad.pad_shape == "circle" || pad.pad_shape == "rect" ||
                                      pad.pad_shape == "oval" || pad.pad_shape == "roundrect";
                const auto it = pad_copper.find(&pad);
                const bool known = it != pad_copper.end() && !it->second.unverified;
                const double width = standard && known ? std::min(pad.size_um.x, pad.size_um.y) : 0;
                surface_width(report, width, pad.position_um, pad.on_layer("F.Cu") ? "F.Cu" : "B.Cu",
                              fp.reference + "-" + pad.pad_number);
            }
            if (!(pad.drill_um > 0.0)) continue;
            if (pad.pad_type != "thru_hole" && pad.pad_type != "np_thru_hole") continue;

            BoardHole bh;
            bh.kind = (pad.pad_type == "np_thru_hole") ? FabHoleClass::Npth : FabHoleClass::Pth;
            bh.pos_um = pad.position_um;
            bh.drill_um = pad.drill_um;
            bh.hole = pad_hole(pad, pad_paste[fi][pi]);
            bh.pad_um = std::min(pad.size_um.x, pad.size_um.y);
            bh.net_name = (bh.kind == FabHoleClass::Npth) ? std::string{} : pad.net_name;
            bh.subject = fp.reference + "-" + pad.pad_number;
            bh.span_layers = all_copper_layers;
            bh.fp_idx = fi;
            bh.pad_idx = pi;
            if (bh.kind == FabHoleClass::Pth) {
                ++report.pth_holes_checked;
                if (layer_limits && !report.copper_mismatch && profile.min_pth_annular_ring_um > 0.0 && bh.pad_um > 0.0) {
                    const PadRing ring = pad_ring(pad, pad_paste[fi][pi], pad_copper.at(&pad).shapes);
                    const double annular = ring.width_um;
                    if (annular < profile.min_pth_annular_ring_um - kGeomEpsUm && !ring.exact) {
                        ++unknown_rings;
                    } else if (annular < profile.min_pth_annular_ring_um - kGeomEpsUm) {
                        FabLimitFinding f;
                        f.code = fab_finding_code_name(FabFindingCode::BelowMinPthAnnularRing);
                        f.layer = all_copper_layers.empty() ? "F.Cu" : all_copper_layers.front();
                        f.x_um = bh.pos_um.x;
                        f.y_um = bh.pos_um.y;
                        f.measured_um = std::max(0.0, annular);
                        f.limit_um = profile.min_pth_annular_ring_um;
                        f.hole_class = "pth";
                        f.subject = bh.subject;
                        f.message = "Component PTH annular ring below profile hard limit";
                        report.hard_limit_findings.push_back(std::move(f));
                    }
                }
            } else {
                ++report.npth_holes_checked;
            }
            holes.push_back(std::move(bh));
        }
    }

    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const auto& v = pcb.vias[vi];
        if (!(v.drill_um > 0.0)) continue;
        ++report.via_holes_checked;

        BoardHole bh;
        bh.kind = FabHoleClass::Via;
        bh.pos_um = v.position_um;
        bh.drill_um = v.drill_um;
        bh.hole = Shape::circle(v.position_um, 0.5 * v.drill_um);
        bh.pad_um = v.size_um;
        bh.net_name = v.net_name;
        std::ostringstream subj;
        subj.imbue(std::locale::classic());
        subj << "via@" << std::fixed << std::setprecision(3) << (v.position_um.x / 1000.0) << ","
             << (v.position_um.y / 1000.0);
        bh.subject = subj.str();
        bh.span_layers = v.span_layers.empty() ? all_copper_layers : v.span_layers;
        bh.via_idx = vi;

        const std::string primary_layer = bh.span_layers.empty() ? "F.Cu" : bh.span_layers.front();
        // Hard capability floor checks for via drill and pad.
        if (layer_limits && profile.min_via_drill_um > 0.0 && v.drill_um < profile.min_via_drill_um - kGeomEpsUm) {
            FabLimitFinding f;
            f.code = fab_finding_code_name(FabFindingCode::BelowMinViaDrill);
            f.layer = primary_layer;
            f.x_um = v.position_um.x;
            f.y_um = v.position_um.y;
            f.measured_um = v.drill_um;
            f.limit_um = profile.min_via_drill_um;
            f.hole_class = "via";
            f.subject = bh.subject;
            f.message = "Via drill diameter below profile hard limit";
            report.hard_limit_findings.push_back(std::move(f));
        }
        if (layer_limits && profile.min_via_pad_um > 0.0 && v.size_um > 0.0 && v.size_um < profile.min_via_pad_um - kGeomEpsUm) {
            FabLimitFinding f;
            f.code = fab_finding_code_name(FabFindingCode::BelowMinViaPad);
            f.layer = primary_layer;
            f.x_um = v.position_um.x;
            f.y_um = v.position_um.y;
            f.measured_um = v.size_um;
            f.limit_um = profile.min_via_pad_um;
            f.hole_class = "via";
            f.subject = bh.subject;
            f.message = "Via pad diameter below profile hard limit";
            report.hard_limit_findings.push_back(std::move(f));
        }

        // Process surcharge: small via drill/pad class (reported separately from hard limits).
        if (layer_limits && check_small_via_surcharge(v.drill_um, v.size_um, profile)) {
            FabSurchargeFinding sf;
            sf.code = fab_finding_code_name(FabFindingCode::SmallViaSurcharge);
            sf.process_option = "small_via_drill";
            sf.layer = primary_layer;
            sf.x_um = v.position_um.x;
            sf.y_um = v.position_um.y;
            sf.drill_um = v.drill_um;
            sf.pad_um = v.size_um;
            sf.declared_in_board = false;
            sf.subject = bh.subject;
            sf.message = "Via drill/pad falls in small-via process surcharge class (dated reference profile, not a price quote)";
            report.surcharge_findings.push_back(std::move(sf));
        }

        // Process surcharge: via-in-pad or untented via overlapping SMD pad or F.Paste/B.Paste.
        const bool touches_f = bh.span_layers.empty() ||
                               std::find(bh.span_layers.begin(), bh.span_layers.end(), "F.Cu") != bh.span_layers.end();
        const bool touches_b = bh.span_layers.empty() ||
                               std::find(bh.span_layers.begin(), bh.span_layers.end(), "B.Cu") != bh.span_layers.end();
        const double via_r = std::max(v.size_um, v.drill_um) * 0.5;
        const Shape via_disk = Shape::circle(v.position_um, via_r);
        const ViaProtection protection = pcb.effective_protection(v);
        const std::string protection_label = via_protection_label(protection);
        if (check_via_prot) {
            if (!profile.offers(via_protection_type(protection))) {
                FabViaProtectionFinding f;
                f.code = "via_protection_not_offered";
                f.type = protection_label;
                f.x_um = v.position_um.x;
                f.y_um = v.position_um.y;
                f.subject = bh.subject;
                f.message = "The profile does not offer this via protection type";
                report.via_protection_findings.push_back(std::move(f));
            } else if (!profile.via_protection_confirmed) {
                auto& [first, count] = unconfirmed_types[protection_label];
                if (count++ == 0) first = &v;
            }
        }
        const bool in_pad_permitted = !check_via_prot || profile.permits_via_in_pad(protection);

        for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
            const auto& fp = pcb.footprints[fi];
            for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
                const auto& pad = fp.pads[pi];
                const PadExtraInfo pextra = (fi < pad_paste.size() && pi < pad_paste[fi].size())
                                                ? pad_paste[fi][pi]
                                                : PadExtraInfo{};
                const bool smd_f = pad.pad_type == "smd" && pad.on_layer("F.Cu");
                const bool smd_b = pad.pad_type == "smd" && pad.on_layer("B.Cu");
                const bool paste_f = pextra.front_paste && protection.tent_front != ViaFeature::Yes;
                const bool paste_b = pextra.back_paste && protection.tent_back != ViaFeature::Yes;

                std::string overlap_layer;
                if (touches_f && (smd_f || paste_f)) overlap_layer = smd_f ? "F.Cu" : "F.Paste";
                else if (touches_b && (smd_b || paste_b)) overlap_layer = smd_b ? "B.Cu" : "B.Paste";
                else continue;

                const auto& exact_pad = pad_copper.at(&pad);
                if (!boxes_within(via_disk.bbox(), exact_pad.bbox, kZeroGap)) continue;
                const bool overlaps = std::any_of(exact_pad.shapes.begin(), exact_pad.shapes.end(), [&](const Shape& sh) {
                    return boxes_within(via_disk.bbox(), sh.bbox(), kZeroGap) && dist_shape_shape(via_disk, sh) <= kZeroGap;
                });
                if (overlaps) {
                    FabSurchargeFinding sf;
                    sf.code = fab_finding_code_name(FabFindingCode::FilledCappedViaRequired);
                    sf.process_option = "epoxy_filled_capped_vippo";
                    sf.layer = overlap_layer;
                    sf.x_um = v.position_um.x;
                    sf.y_um = v.position_um.y;
                    sf.drill_um = v.drill_um;
                    sf.pad_um = v.size_um;
                    sf.declared_in_board = via_protection_type(protection) == ViaProtectionType::VII;
                    sf.subject = bh.subject;
                    sf.overlap_target = fp.reference + "-" + pad.pad_number;
                    sf.message =
                        "Via overlaps soldered SMD pad or paste aperture and requires epoxy-filled and capped VIPPO processing";
                    report.surcharge_findings.push_back(std::move(sf));
                    if (!in_pad_permitted) {
                        FabViaProtectionFinding f;
                        f.code = "via_in_pad_not_permitted";
                        f.type = protection_label;
                        f.x_um = v.position_um.x;
                        f.y_um = v.position_um.y;
                        f.subject = bh.subject;
                        f.overlap_target = fp.reference + "-" + pad.pad_number;
                        f.message = "A via in a pad must be type VII and the profile must offer type VII";
                        report.via_protection_findings.push_back(std::move(f));
                    }
                }
            }
        }

        holes.push_back(std::move(bh));
    }

    for (const auto& [type, vias] : unconfirmed_types) {
        FabViaProtectionFinding f;
        f.code = "via_protection_not_confirmed";
        f.type = type;
        f.x_um = vias.first->position_um.x;
        f.y_um = vias.first->position_um.y;
        f.subject = std::to_string(vias.second) + (vias.second == 1 ? " via" : " vias");
        f.message = "No dated source confirms that the supplier offers this via protection type (" +
                    profile.via_protection_source + ")";
        report.via_protection_findings.push_back(std::move(f));
    }

    // Hole-to-hole clearance checks: pth_to_hole and via_to_via.
    // The position gives the order of the two holes, thus the order of the file has no effect.
    auto hole_order_key = [](const BoardHole& h) {
        return std::tie(h.pos_um.x, h.pos_um.y, h.subject, h.drill_um, h.span_layers);
    };
    for (std::size_t i = 0; i < holes.size(); ++i) {
        const auto& a = holes[i];
        for (std::size_t j = i + 1; j < holes.size(); ++j) {
            const auto& b = holes[j];
            if (!spans_overlap_layers(a.span_layers, b.span_layers)) continue;
            const double wall_gap = dist_shape_shape(a.hole, b.hole);
            const bool swap = hole_order_key(b) < hole_order_key(a);
            const BoardHole& first = swap ? b : a;
            const BoardHole& second = swap ? a : b;
            if (a.kind == FabHoleClass::Pth || b.kind == FabHoleClass::Pth) {
                if (profile.pth_to_hole_um > 0.0 && wall_gap < profile.pth_to_hole_um - kGeomEpsUm) {
                    FabLimitFinding f;
                    f.code = fab_finding_code_name(FabFindingCode::PthToHole);
                    f.layer = all_copper_layers.empty() ? "F.Cu" : all_copper_layers.front();
                    f.x_um = 0.5 * (first.pos_um.x + second.pos_um.x);
                    f.y_um = 0.5 * (first.pos_um.y + second.pos_um.y);
                    f.measured_um = std::max(0.0, wall_gap);
                    f.limit_um = profile.pth_to_hole_um;
                    f.hole_class = "pth";
                    f.subject = first.subject;
                    f.other = second.subject;
                    f.message = "Component PTH hole wall-to-hole clearance below profile limit";
                    report.hard_limit_findings.push_back(std::move(f));
                }
            } else if (a.kind == FabHoleClass::Via && b.kind == FabHoleClass::Via) {
                if (profile.via_to_via_um > 0.0 && wall_gap < profile.via_to_via_um - kGeomEpsUm) {
                    FabLimitFinding f;
                    f.code = fab_finding_code_name(FabFindingCode::ViaToVia);
                    f.layer = first.span_layers.empty() ? "F.Cu" : first.span_layers.front();
                    f.x_um = 0.5 * (first.pos_um.x + second.pos_um.x);
                    f.y_um = 0.5 * (first.pos_um.y + second.pos_um.y);
                    f.measured_um = std::max(0.0, wall_gap);
                    f.limit_um = profile.via_to_via_um;
                    f.hole_class = "via";
                    f.subject = first.subject;
                    f.other = second.subject;
                    f.message = "Via hole wall-to-via hole wall clearance below profile limit";
                    report.hard_limit_findings.push_back(std::move(f));
                }
            }
        }
    }

    // Gather per-layer copper items (tracks, arcs, pads, vias, filled zones).
    struct CopperElem {
        std::string net_name;
        std::string label;
        Shape shape;
        Box bbox;
        std::size_t fp_idx = std::numeric_limits<std::size_t>::max();
        std::size_t pad_idx = std::numeric_limits<std::size_t>::max();
        std::size_t via_idx = std::numeric_limits<std::size_t>::max();
        const KiCadArc* arc = nullptr;  // Use the exact distance to this arc, not the shape.
    };
    std::map<std::string, std::vector<CopperElem>> copper_by_layer;

    for (const auto& seg : pcb.segments) {
        if (seg.layer.empty() || !(seg.width_um > 0.0)) continue;
        Shape s = Shape::capsule(seg.start_um, seg.end_um, 0.5 * seg.width_um);
        copper_by_layer[seg.layer].push_back({seg.net_name, "track:" + seg.net_name, s, s.bbox()});
    }
    for (const auto& arc : pcb.arcs) {
        if (arc.layer.empty() || !(arc.width_um > 0.0)) continue;
        CopperElem elem{arc.net_name, "arc:" + arc.net_name, {}, {}};
        elem.arc = &arc;
        for (const auto& c : arc.chords(true)) {
            elem.bbox.add(Shape::capsule(c.start_um, c.end_um, 0.5 * c.width_um).bbox());
        }
        copper_by_layer[arc.layer].push_back(std::move(elem));
    }

    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const auto& fp = pcb.footprints[fi];
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const auto& pad = fp.pads[pi];
            if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            const auto& exact_pad = pad_copper.at(&pad);
            const std::string lbl = fp.reference + "-" + pad.pad_number;
            for (const Shape& s : exact_pad.shapes) {
                const Box bb = s.bbox();
                for (const auto& ln : pad.copper_layers) {
                    copper_by_layer[ln].push_back({pad.net_name, lbl, s, bb, fi, pi,
                                                   std::numeric_limits<std::size_t>::max()});
                }
            }
        }
    }
    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const auto& v = pcb.vias[vi];
        if (!(v.size_um > 0.0)) continue;
        const Shape s = Shape::circle(v.position_um, 0.5 * v.size_um);
        const Box bb = s.bbox();
        const auto& layers = v.span_layers.empty() ? all_copper_layers : v.span_layers;
        for (const auto& ln : layers) {
            copper_by_layer[ln].push_back({v.net_name, "via:" + v.net_name, s, bb,
                                           std::numeric_limits<std::size_t>::max(),
                                           std::numeric_limits<std::size_t>::max(), vi});
        }
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.layer.empty() || fp.pts_um.size() < 3) continue;
            Shape s = Shape::polygon(fp.pts_um);
            Box bb = fp.bbox_um.empty() ? s.bbox() : fp.bbox_um;
            copper_by_layer[fp.layer].push_back({fp.net_name.empty() ? z.net_name : fp.net_name,
                                                 "zone:" + (fp.net_name.empty() ? z.net_name : fp.net_name),
                                                 std::move(s), bb});
        }
    }

    // Hole-to-copper clearances: pth_to_copper_outer, pth_to_copper_inner, npth_to_copper, via_to_copper.
    bool need_inner_via = !profile.is_user_supplied() && profile.id == "oshpark_4l" &&
                          !profile.limit_confirmed("via_to_copper");
    for (const auto& bh : holes) {
        const Box hbox = bh.hole.bbox();
        for (const auto& ln : bh.span_layers) {
            auto it_layer = copper_by_layer.find(ln);
            if (it_layer == copper_by_layer.end()) continue;
            const bool is_inner = pcb.is_inner_copper_layer(ln);
            double limit = 0.0;
            std::string code;
            if (bh.kind == FabHoleClass::Npth) {
                limit = profile.npth_to_copper_um;
                code = fab_finding_code_name(FabFindingCode::NpthToCopper);
            } else if (bh.kind == FabHoleClass::Pth) {
                limit = is_inner ? profile.pth_to_copper_inner_um : profile.pth_to_copper_outer_um;
                code = fab_finding_code_name(is_inner ? FabFindingCode::PthToCopperInner
                                                      : FabFindingCode::PthToCopperOuter);
            } else {
                limit = profile.via_to_copper_um;
                code = fab_finding_code_name(FabFindingCode::ViaToCopper);
            }
            if (!(limit > 0.0)) continue;

            std::vector<std::pair<double, const std::string*>> close;
            for (const auto& elem : it_layer->second) {
                if (bh.kind == FabHoleClass::Pth && elem.fp_idx == bh.fp_idx && elem.pad_idx == bh.pad_idx) continue;
                if (bh.kind == FabHoleClass::Via && elem.via_idx == bh.via_idx) continue;
                if (bh.kind != FabHoleClass::Npth && !bh.net_name.empty() && elem.net_name == bh.net_name) continue;
                // A gap outside the inherited search radius can still miss the inner-layer requirement.
                if (need_inner_via && is_inner && bh.kind == FabHoleClass::Via) {
                    report.unverified_board_limits.emplace_back("via_to_copper");
                    need_inner_via = false;
                }
                if (!boxes_within(hbox, elem.bbox, limit)) continue;
                const double gap = elem.arc ? detail::arc_shape_gap(*elem.arc, bh.hole) : dist_shape_shape(bh.hole, elem.shape);
                if (gap < limit - kGeomEpsUm) close.push_back({gap, &elem.label});
            }
            if (!close.empty()) {
                const double worst_gap = std::min_element(close.begin(), close.end())->first;
                // Of the copper at the same distance, name the first label: the order of the file has no effect.
                const std::string* worst_other = nullptr;
                for (const auto& [gap, label] : close)
                    if (gap <= worst_gap + kGeomEpsUm && (!worst_other || *label < *worst_other)) worst_other = label;
                FabLimitFinding f;
                f.code = code;
                f.layer = ln;
                f.x_um = bh.pos_um.x;
                f.y_um = bh.pos_um.y;
                f.measured_um = worst_gap;
                f.limit_um = limit;
                f.hole_class = fab_hole_class_name(bh.kind);
                f.subject = bh.subject;
                f.other = *worst_other;
                f.message = "Hole wall-to-copper clearance below profile limit";
                report.hard_limit_findings.push_back(std::move(f));
            }
        }
    }

    if (!layer_limits) {
        report.limits_not_checked.push_back({"min_pth_annular_ring", false, report.pth_holes_checked, detail::kNoRingLimit});
        if (report.via_holes_checked > 0) {
            report.drill_mismatch = true;
            for (const char* key : {"min_via_drill", "min_via_pad"})
                report.limits_not_checked.push_back(
                    {key, false, report.via_holes_checked, "The via limits are for 2 or more copper layers"});
        }
        if (report.pth_holes_checked > 0) report.drill_mismatch = true;
    } else {
        if (!report.copper_mismatch && !(profile.min_pth_annular_ring_um > 0.0))
            report.limits_not_checked.push_back({"min_pth_annular_ring", false, 0, "The profile gives no value"});
        if (!(profile.min_via_drill_um > 0.0))
            report.limits_not_checked.push_back({"min_via_drill", false, 0, "The profile gives no value"});
        if (!(profile.min_via_pad_um > 0.0))
            report.limits_not_checked.push_back({"min_via_pad", false, 0, "The profile gives no value"});
    }
    for (const auto& [lim_name, lim_val] :
         {std::pair{"pth_to_copper_outer", profile.pth_to_copper_outer_um},
          std::pair{"pth_to_copper_inner", profile.pth_to_copper_inner_um},
          std::pair{"npth_to_copper", profile.npth_to_copper_um},
          std::pair{"pth_to_hole", profile.pth_to_hole_um},
          std::pair{"via_to_via", profile.via_to_via_um},
          std::pair{"via_to_copper", profile.via_to_copper_um}}) {
        if (!(lim_val > 0.0))
            report.limits_not_checked.push_back({lim_name, false, 0, "The profile gives no value"});
    }
    if (unknown_rings > 0) {
        report.limits_not_checked.push_back({"min_pth_annular_ring", true, unknown_rings,
                                             "The ring of a custom pad with more than one shape is not measured"});
    }
    detail::check_board_copper_limits(pcb, profile, report);

    sort_findings(report);
    return report;
}

// ---------------------------------------------------------------------------
// 3. Gerber/Drill Hole-Class, Copper Spacing, Surcharge, and Erosion Audit
// ---------------------------------------------------------------------------

namespace {

struct GerberHoleMeta {
    FabHoleClass kind = FabHoleClass::Pth;
    double pad_um = 0.0;
    std::string subject;
    bool overlaps_smd_flash = false;
    std::string smd_layer;
};

GerberHoleMeta classify_gerber_hole(const GerberReadResult& res, std::size_t hole_idx,
                                    const std::vector<detail::GerberBoxIndex>& layer_boxes) {
    const auto& h = res.holes[hole_idx];
    GerberHoleMeta meta;
    std::ostringstream subj;
    subj.imbue(std::locale::classic());
    subj << (h.plating == GerberDrillPlating::NonPlated ? "npth" : "hole") << "#" << hole_idx;
    if (!h.component_attr.empty()) {
        subj.str("");
        subj << h.component_attr;
        if (!h.pin_attr.empty()) subj << "-" << h.pin_attr;
    }
    meta.subject = subj.str();

    if (h.plating == GerberDrillPlating::NonPlated) {
        meta.kind = FabHoleClass::Npth;
        return meta;
    }

    bool saw_via_attr = (to_lower_ascii(h.component_attr) == "via");
    bool saw_comp_attr = (!h.pin_attr.empty() || (!h.component_attr.empty() && !saw_via_attr));
    const std::string src_lo = to_lower_ascii(h.source_file);
    if (src_lo.find("via") != std::string::npos && !saw_comp_attr) saw_via_attr = true;

    const double h_rad = 0.5 * h.diameter_um;
    const int copper_count = std::max(1, res.job.copper_layer_count);
    for (std::size_t li = 0; li < res.layers.size(); ++li) {
        const auto& ld = res.layers[li];
        if (ld.role != GerberFileRole::Copper) continue;
        if (h.span_from >= 0 && h.span_to >= h.span_from &&
            (ld.copper_index < h.span_from || ld.copper_index > h.span_to)) {
            continue;
        }
        const bool is_outer = (ld.copper_index == 0 || ld.copper_index == copper_count - 1);
        const Box point{h.start_um.x, h.start_um.y, h.start_um.x, h.start_um.y};
        for (const auto oi : layer_boxes[li].query(point, h_rad + 10.0 + kGeomEpsUm)) {
            const auto& op = ld.ops[oi];
            const Box bb = op.shape.bbox();
            if (!bb.inflated(h_rad + 10.0).contains(h.start_um)) continue;
            const double d_center = norm(op.anchor_um - h.start_um);
            const std::string af = to_lower_ascii(op.aper_function);
            if (d_center <= h_rad + 25.0) {
                const double w = bb.x1 - bb.x0;
                const double hh = bb.y1 - bb.y0;
                const double dia = std::min(w, hh);
                if (dia > meta.pad_um) meta.pad_um = dia;
                if (af.find("viapad") != std::string::npos) saw_via_attr = true;
                else if (af.find("componentpad") != std::string::npos) saw_comp_attr = true;
            }
            if (is_outer && af.find("smdpad") != std::string::npos) {
                if (dist_shape_shape(h.shape(), op.shape) <= kZeroGap) {
                    meta.overlaps_smd_flash = true;
                    meta.smd_layer = ld.name;
                }
            }
        }
    }

    if (saw_via_attr && !saw_comp_attr) meta.kind = FabHoleClass::Via;
    else if (saw_comp_attr || h.is_slot) meta.kind = FabHoleClass::Pth;
    else meta.kind = (h.diameter_um <= 450.0 + kGeomEpsUm) ? FabHoleClass::Via : FabHoleClass::Pth;
    return meta;
}

const FabLimitSource* find_profile_source(const FabCapabilityProfile& profile, std::string_view limit) {
    for (const auto& src : profile.sources) {
        if (src.limit == limit) return &src;
    }
    return nullptr;
}

std::string format_slot_source_label(const FabLimitSource* src) {
    if (!src) return {};
    std::string out = src->page;
    if (!src->read_on.empty()) out += " (read " + src->read_on + ")";
    return out;
}

const char* slot_plating_str(GerberDrillPlating plating) {
    switch (plating) {
        case GerberDrillPlating::Plated: return "plated";
        case GerberDrillPlating::NonPlated: return "non_plated";
        case GerberDrillPlating::Unknown: return "unknown";
    }
    return "unknown";
}

const char* slot_cut_kind_str(GerberDrillCutKind kind) {
    switch (kind) {
        case GerberDrillCutKind::StraightG85: return "straight_g85";
        case GerberDrillCutKind::StraightRouted: return "straight_routed";
        case GerberDrillCutKind::Compound: return "compound";
    }
    return "compound";
}

void audit_gerber_plated_slots(const GerberReadResult& res, const FabCapabilityProfile& profile,
                               FabProfileAuditReport& report) {
    constexpr double kSlotEpsUm = 1e-7;
    FabPlatedSlotAudit slots;

    for (const auto& h : res.holes) {
        if (h.cut_id < 0) ++slots.excluded_round_holes;
    }

    const FabLimitSource* width_src = find_profile_source(profile, "min_plated_slot_width");
    const FabLimitSource* ratio_src = find_profile_source(profile, "min_plated_slot_length_ratio");
    const bool width_confirmed = profile.min_plated_slot_width_um && profile.limit_confirmed("min_plated_slot_width");
    const bool ratio_confirmed =
        profile.min_plated_slot_length_ratio && profile.limit_confirmed("min_plated_slot_length_ratio");

    auto build_limit_status = [&](const char* limit_name, const std::optional<double>& value,
                                  const FabLimitSource* src) -> FabPlatedSlotLimitStatus {
        FabPlatedSlotLimitStatus st;
        st.limit = limit_name;
        st.value = value;
        if (src) {
            st.page = src->page;
            st.read_on = src->read_on;
            st.conditions = src->conditions;
        }
        if (value) {
            st.status = profile.limit_confirmed(limit_name) ? "confirmed" : "unconfirmed";
        } else if (src && !src->confirmed) {
            st.status = "conflicting";
        } else {
            st.status = "missing";
            if (st.conditions.empty()) st.conditions = "The profile gives no value";
        }
        return st;
    };

    const FabPlatedSlotLimitStatus width_status =
        build_limit_status("min_plated_slot_width", profile.min_plated_slot_width_um, width_src);
    const FabPlatedSlotLimitStatus ratio_status =
        build_limit_status("min_plated_slot_length_ratio", profile.min_plated_slot_length_ratio, ratio_src);
    slots.limit_statuses.push_back(width_status);
    slots.limit_statuses.push_back(ratio_status);

    const std::string width_source_text = format_slot_source_label(width_src);
    const std::string ratio_source_text = format_slot_source_label(ratio_src);

    for (const auto& cut : res.drill_cuts) {
        if (cut.plating == GerberDrillPlating::NonPlated) {
            ++slots.excluded_unplated_slots;
            continue;
        }
        const bool unknown_plating = (cut.plating == GerberDrillPlating::Unknown);
        const bool is_compound = (cut.kind == GerberDrillCutKind::Compound);
        if (unknown_plating || is_compound) {
            Vec2 ca = cut.start_um;
            Vec2 cb = cut.end_um;
            if (!is_compound && (cb.x < ca.x - kSlotEpsUm || (std::fabs(cb.x - ca.x) <= kSlotEpsUm && cb.y < ca.y))) {
                std::swap(ca, cb);
            }
            FabPlatedSlotUnassessed u;
            u.file = cut.source_file;
            u.tool_id = cut.tool_id;
            u.start_um = ca;
            u.end_um = cb;
            u.center_um = {0.5 * (ca.x + cb.x), 0.5 * (ca.y + cb.y)};
            u.width_um = cut.diameter_um;
            u.plating = slot_plating_str(cut.plating);
            u.cut_kind = slot_cut_kind_str(cut.kind);
            u.move_count = cut.move_count;
            u.has_arc = cut.has_arc;
            if (unknown_plating && is_compound) {
                u.reason = "unknown_plating_and_compound_path";
                u.message = "Drill cut in " + cut.source_file + " (T" + std::to_string(cut.tool_id) +
                            ") has unknown plating and an unsupported compound path; left unassessed";
            } else if (unknown_plating) {
                u.reason = "unknown_plating";
                u.message = "Drill slot in " + cut.source_file + " (T" + std::to_string(cut.tool_id) +
                            ") has unknown plating; left unassessed";
            } else {
                u.reason = "unsupported_compound_path";
                u.message = "Drill cut in " + cut.source_file + " (T" + std::to_string(cut.tool_id) +
                            ") is an unsupported compound path (" + std::to_string(cut.move_count) +
                            (cut.has_arc ? " moves with arc" : " moves") + "); left unassessed";
            }
            slots.unassessed_slots.push_back(std::move(u));
            ++slots.unassessed_count;
            continue;
        }

        Vec2 a = cut.start_um;
        Vec2 b = cut.end_um;
        if (b.x < a.x - kSlotEpsUm || (std::fabs(b.x - a.x) <= kSlotEpsUm && b.y < a.y)) {
            std::swap(a, b);
        }
        const Vec2 center{0.5 * (a.x + b.x), 0.5 * (a.y + b.y)};
        const double width_um = cut.diameter_um;
        const double travel_um = std::hypot(b.x - a.x, b.y - a.y);
        const double overall_length_um = travel_um + width_um;
        const double ratio = width_um > 0.0 ? (overall_length_um / width_um) : 0.0;

        FabPlatedSlotRecord rec;
        rec.file = cut.source_file;
        rec.tool_id = cut.tool_id;
        rec.start_um = a;
        rec.end_um = b;
        rec.center_um = center;
        rec.width_um = width_um;
        rec.travel_um = travel_um;
        rec.overall_length_um = overall_length_um;
        rec.length_to_width_ratio = ratio;
        rec.min_width_um = profile.min_plated_slot_width_um;
        rec.min_length_ratio = profile.min_plated_slot_length_ratio;
        if (profile.min_plated_slot_length_ratio) {
            rec.min_overall_length_um = *profile.min_plated_slot_length_ratio * width_um;
        }
        rec.width_confirmed = width_confirmed;
        rec.ratio_confirmed = ratio_confirmed;
        rec.width_source = width_source_text;
        rec.ratio_source = ratio_source_text;

        const std::string primary_layer =
            (cut.span_from >= 0 && static_cast<std::size_t>(cut.span_from) < res.job.copper_layer_names.size())
                ? res.job.copper_layer_names[static_cast<std::size_t>(cut.span_from)]
                : "F.Cu";
        const std::string slot_subject = cut.source_file + ":T" + std::to_string(cut.tool_id);

        if (profile.min_plated_slot_width_um && width_um < *profile.min_plated_slot_width_um - kSlotEpsUm) {
            rec.width_breached = true;
            ++slots.breach_count;
            if (width_confirmed) ++slots.confirmed_breach_count;
            std::ostringstream msg;
            msg.imbue(std::locale::classic());
            msg << std::fixed << std::setprecision(4) << "Plated slot in " << cut.source_file << " T" << cut.tool_id
                << " width " << width_um << " um (overall length " << overall_length_um << " um, ratio "
                << std::setprecision(6) << ratio << ") is below minimum width " << std::setprecision(4)
                << *profile.min_plated_slot_width_um << " um";
            if (!width_source_text.empty()) msg << " [" << width_source_text << "]";

            FabLimitFinding f;
            f.code = fab_finding_code_name(FabFindingCode::BelowMinPlatedSlotWidth);
            f.layer = primary_layer;
            f.x_um = center.x;
            f.y_um = center.y;
            f.measured_um = width_um;
            f.limit_um = *profile.min_plated_slot_width_um;
            f.hole_class = "pth";
            f.subject = slot_subject;
            f.message = msg.str();
            report.hard_limit_findings.push_back(std::move(f));
        }

        if (profile.min_plated_slot_length_ratio &&
            overall_length_um < *profile.min_plated_slot_length_ratio * width_um - kSlotEpsUm) {
            rec.ratio_breached = true;
            ++slots.breach_count;
            if (ratio_confirmed) ++slots.confirmed_breach_count;
            const double min_overall = *profile.min_plated_slot_length_ratio * width_um;
            std::ostringstream msg;
            msg.imbue(std::locale::classic());
            msg << std::fixed << std::setprecision(4) << "Plated slot in " << cut.source_file << " T" << cut.tool_id
                << " overall length " << overall_length_um << " um (width " << width_um << " um, travel " << travel_um
                << " um, ratio " << std::setprecision(6) << ratio << ") is below minimum length-to-width ratio "
                << *profile.min_plated_slot_length_ratio << " (min overall length " << std::setprecision(4)
                << min_overall << " um)";
            if (!ratio_source_text.empty()) msg << " [" << ratio_source_text << "]";

            FabLimitFinding f;
            f.code = fab_finding_code_name(FabFindingCode::BelowMinPlatedSlotLengthRatio);
            f.layer = primary_layer;
            f.x_um = center.x;
            f.y_um = center.y;
            f.measured_um = overall_length_um;
            f.limit_um = min_overall;
            f.hole_class = "pth";
            f.subject = slot_subject;
            f.message = msg.str();
            report.hard_limit_findings.push_back(std::move(f));
        }

        slots.assessed_slots.push_back(std::move(rec));
        ++slots.straight_plated_checked;
    }

    std::sort(slots.assessed_slots.begin(), slots.assessed_slots.end(),
              [](const FabPlatedSlotRecord& a, const FabPlatedSlotRecord& b) {
                  return std::tie(a.file, a.center_um.x, a.center_um.y, a.start_um.x, a.start_um.y, a.end_um.x,
                                  a.end_um.y, a.tool_id, a.width_um) <
                         std::tie(b.file, b.center_um.x, b.center_um.y, b.start_um.x, b.start_um.y, b.end_um.x,
                                  b.end_um.y, b.tool_id, b.width_um);
              });
    std::sort(slots.unassessed_slots.begin(), slots.unassessed_slots.end(),
              [](const FabPlatedSlotUnassessed& a, const FabPlatedSlotUnassessed& b) {
                  return std::tie(a.file, a.center_um.x, a.center_um.y, a.start_um.x, a.start_um.y, a.end_um.x,
                                  a.end_um.y, a.tool_id, a.reason) <
                         std::tie(b.file, b.center_um.x, b.center_um.y, b.start_um.x, b.start_um.y, b.end_um.x,
                                  b.end_um.y, b.tool_id, b.reason);
              });

    for (const auto& st : slots.limit_statuses) {
        if (st.status == "missing" || st.status == "conflicting") {
            report.limits_not_checked.push_back({st.limit, false, slots.straight_plated_checked, st.conditions});
        } else if (slots.unassessed_count > 0) {
            report.limits_not_checked.push_back(
                {st.limit, true, slots.unassessed_count,
                 "Skipped unassessed drill cuts with unknown plating or unsupported compound paths"});
        }
    }

    report.plated_slots = std::move(slots);
}

}  // namespace

FabProfileAuditReport detail::audit_gerber_with_connectivity(const GerberReadResult& res,
                                                            const GerberPhysicalConnectivity& phys,
                                                            const FabCapabilityProfile* selected) {
    FabProfileAuditReport report;
    report.profile = selected ? *selected : standard_multilayer_fab_profile_2026();
    const auto& profile = report.profile;
    if (selected) {
        const auto mismatch = gerber_profile_layer_mismatch(res, profile);
        if (!mismatch.empty()) {
            report.layer_mismatch = true;
            report.limits_not_checked.push_back({"profile", false, 0, mismatch});
            return report;
        }
    }

    report.eroded_connectivity = erode_copper(res, profile.min_track_width_um, phys);

    for (const auto& sf : report.eroded_connectivity->sliver_findings) {
        FabLimitFinding f;
        f.code = sf.code;
        f.layer = sf.layer;
        f.x_um = sf.x_um;
        f.y_um = sf.y_um;
        f.measured_um = sf.measured_width_um;
        f.limit_um = sf.min_track_width_um;
        f.subject = "island#" + std::to_string(sf.nominal_island_id);
        f.message = sf.message;
        report.hard_limit_findings.push_back(std::move(f));
    }

    std::vector<int> island_group(res.islands.size(), -1);
    for (const auto& g : phys.physical_groups) {
        for (int iid : g.island_ids) {
            if (iid >= 0 && static_cast<std::size_t>(iid) < island_group.size()) {
                island_group[static_cast<std::size_t>(iid)] = g.id;
            }
        }
    }

    const int copper_count = std::max(1, res.job.copper_layer_count);

    const bool measure_surface = check_surface_width(report);
    bool identified_pad = false;
    std::vector<detail::GerberBoxIndex> layer_boxes;
    for (const auto& ld : res.layers) {
        const bool copper = ld.role == GerberFileRole::Copper;
        const bool outer = copper && (ld.copper_index == 0 || ld.copper_index == copper_count - 1);
        layer_boxes.emplace_back(ld.ops.size(), [&](auto i) {
            const auto& op = ld.ops[i];
            const bool relevant = (copper && op.is_flash) || ld.role == GerberFileRole::Paste;
            return relevant && op.polarity == GerberPolarity::Dark ? op.shape.bbox() : Box{};
        });
        if (!measure_surface || !outer || ld.file_polarity_negative) continue;
        for (std::size_t i = 0; i < ld.ops.size(); ++i) {
            const auto& op = ld.ops[i];
            if (!op.is_flash || op.polarity != GerberPolarity::Dark ||
                to_lower_ascii(op.aper_function.substr(0, op.aper_function.find(','))) != "smdpad") continue;
            identified_pad = true;
            const auto subject = op.component_attr.empty() ? "flash#" + std::to_string(i)
                                                           : op.component_attr + "-" + op.pin_attr;
            surface_width(report, flash_width(op.shape), op.anchor_um, ld.name, subject);
        }
    }
    if (measure_surface && !identified_pad)
        report.limits_not_checked.push_back({"min_surface_pad_width", false, 0, "No outer copper SMDPad flashes"});
    const detail::GerberBoxIndex island_boxes(res.islands.size(), [&](auto i) { return res.islands[i].bbox_um; });
    const detail::GerberBoxIndex hole_boxes(res.holes.size(), [&](auto i) { return res.holes[i].shape().bbox(); });

    // Classify all Gerber/Excellon holes and check per-hole hard limits and surcharges.
    std::vector<GerberHoleMeta> hmetas(res.holes.size());
    std::vector<int> hole_group(res.holes.size(), -1);
    for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
        hmetas[hi] = classify_gerber_hole(res, hi, layer_boxes);
        if (!phys.hole_touched_islands[hi].empty()) {
            const int first_iid = phys.hole_touched_islands[hi][0];
            if (first_iid >= 0 && static_cast<std::size_t>(first_iid) < island_group.size()) {
                hole_group[hi] = island_group[static_cast<std::size_t>(first_iid)];
            }
        }
        const auto& h = res.holes[hi];
        const auto& hm = hmetas[hi];
        const std::string primary_layer =
            (h.span_from >= 0 && static_cast<std::size_t>(h.span_from) < res.job.copper_layer_names.size())
                ? res.job.copper_layer_names[static_cast<std::size_t>(h.span_from)]
                : "F.Cu";

        if (hm.kind == FabHoleClass::Pth) {
            ++report.pth_holes_checked;
            if (profile.min_pth_annular_ring_um > 0.0 && hm.pad_um > 0.0) {
                const double annular = 0.5 * (hm.pad_um - h.diameter_um);
                if (annular < profile.min_pth_annular_ring_um - kGeomEpsUm) {
                    FabLimitFinding f;
                    f.code = fab_finding_code_name(FabFindingCode::BelowMinPthAnnularRing);
                    f.layer = primary_layer;
                    f.x_um = h.start_um.x;
                    f.y_um = h.start_um.y;
                    f.measured_um = std::max(0.0, annular);
                    f.limit_um = profile.min_pth_annular_ring_um;
                    f.hole_class = "pth";
                    f.subject = hm.subject;
                    f.message = "Component PTH annular ring below profile hard limit";
                    report.hard_limit_findings.push_back(std::move(f));
                }
            }
        } else if (hm.kind == FabHoleClass::Npth) {
            ++report.npth_holes_checked;
        } else {
            ++report.via_holes_checked;
            if (profile.min_via_drill_um > 0.0 && h.diameter_um > 0.0 &&
                h.diameter_um < profile.min_via_drill_um - kGeomEpsUm) {
                FabLimitFinding f;
                f.code = fab_finding_code_name(FabFindingCode::BelowMinViaDrill);
                f.layer = primary_layer;
                f.x_um = h.start_um.x;
                f.y_um = h.start_um.y;
                f.measured_um = h.diameter_um;
                f.limit_um = profile.min_via_drill_um;
                f.hole_class = "via";
                f.subject = hm.subject;
                f.message = "Via drill diameter below profile hard limit";
                report.hard_limit_findings.push_back(std::move(f));
            }
            if (profile.min_via_pad_um > 0.0 && hm.pad_um > 0.0 && hm.pad_um < profile.min_via_pad_um - kGeomEpsUm) {
                FabLimitFinding f;
                f.code = fab_finding_code_name(FabFindingCode::BelowMinViaPad);
                f.layer = primary_layer;
                f.x_um = h.start_um.x;
                f.y_um = h.start_um.y;
                f.measured_um = hm.pad_um;
                f.limit_um = profile.min_via_pad_um;
                f.hole_class = "via";
                f.subject = hm.subject;
                f.message = "Via pad diameter below profile hard limit";
                report.hard_limit_findings.push_back(std::move(f));
            }
            if (check_small_via_surcharge(h.diameter_um, hm.pad_um, profile)) {
                FabSurchargeFinding sf;
                sf.code = fab_finding_code_name(FabFindingCode::SmallViaSurcharge);
                sf.process_option = "small_via_drill";
                sf.layer = primary_layer;
                sf.x_um = h.start_um.x;
                sf.y_um = h.start_um.y;
                sf.drill_um = h.diameter_um;
                sf.pad_um = hm.pad_um;
                sf.subject = hm.subject;
                sf.message = "Via drill/pad falls in small-via process surcharge class (dated reference profile, not a price quote)";
                report.surcharge_findings.push_back(std::move(sf));
            }

            // Check Gerber Paste layers and SMDPad flashes for filled_capped_via_required.
            bool vip_flagged = false;
            const Shape via_shape =
                hm.pad_um > h.diameter_um ? Shape::circle(h.start_um, 0.5 * hm.pad_um) : h.shape();
            for (std::size_t li = 0; li < res.layers.size(); ++li) {
                const auto& ld = res.layers[li];
                if (ld.role != GerberFileRole::Paste) continue;
                const std::string lname_lo = to_lower_ascii(ld.name + " " + ld.path);
                const bool is_bot = (lname_lo.find("b.paste") != std::string::npos ||
                                     lname_lo.find("b_paste") != std::string::npos ||
                                     lname_lo.find("bot") != std::string::npos ||
                                     lname_lo.find(".gbp") != std::string::npos);
                const int target_cu = is_bot ? (copper_count - 1) : 0;
                if (h.span_from >= 0 && h.span_to >= h.span_from &&
                    (target_cu < h.span_from || target_cu > h.span_to)) {
                    continue;
                }
                for (const auto oi : layer_boxes[li].query(via_shape.bbox(), kZeroGap)) {
                    const auto& op = ld.ops[oi];
                    if (dist_shape_shape(via_shape, op.shape) <= kZeroGap) {
                        FabSurchargeFinding sf;
                        sf.code = fab_finding_code_name(FabFindingCode::FilledCappedViaRequired);
                        sf.process_option = "epoxy_filled_capped_vippo";
                        sf.layer = is_bot ? "B.Paste" : "F.Paste";
                        sf.x_um = h.start_um.x;
                        sf.y_um = h.start_um.y;
                        sf.drill_um = h.diameter_um;
                        sf.pad_um = hm.pad_um;
                        sf.subject = hm.subject;
                        sf.overlap_target = ld.name.empty() ? ld.path : ld.name;
                        sf.message =
                            "Via overlaps paste aperture in Gerber output and requires epoxy-filled and capped VIPPO processing";
                        report.surcharge_findings.push_back(std::move(sf));
                        vip_flagged = true;
                        break;
                    }
                }
                if (vip_flagged) break;
            }
            if (!vip_flagged && hm.overlaps_smd_flash) {
                FabSurchargeFinding sf;
                sf.code = fab_finding_code_name(FabFindingCode::FilledCappedViaRequired);
                sf.process_option = "epoxy_filled_capped_vippo";
                sf.layer = hm.smd_layer.empty() ? primary_layer : hm.smd_layer;
                sf.x_um = h.start_um.x;
                sf.y_um = h.start_um.y;
                sf.drill_um = h.diameter_um;
                sf.pad_um = hm.pad_um;
                sf.subject = hm.subject;
                sf.overlap_target = "SMDPad";
                sf.message =
                    "Via overlaps soldered SMD pad aperture and requires epoxy-filled and capped VIPPO processing";
                report.surcharge_findings.push_back(std::move(sf));
            }
        }
    }

    // Hole-to-hole clearance checks on Gerber drill hits. The position gives the order of the two holes.
    auto gerber_hole_key = [&](std::size_t idx) {
        const auto& h = res.holes[idx];
        return std::tie(h.start_um.x, h.start_um.y, hmetas[idx].subject, h.diameter_um);
    };
    for (std::size_t i = 0; i < res.holes.size(); ++i) {
        const auto& ha = res.holes[i];
        const Shape sa = ha.shape();
        const double margin = std::max(profile.pth_to_hole_um, profile.via_to_via_um);
        for (const auto j : hole_boxes.query(sa.bbox(), margin, i + 1)) {
            const auto& hb = res.holes[j];
            if (ha.cut_id >= 0 && ha.cut_id == hb.cut_id && ha.source_file == hb.source_file) continue;
            if (ha.span_from >= 0 && ha.span_to >= ha.span_from && hb.span_from >= 0 && hb.span_to >= hb.span_from) {
                if (ha.span_to < hb.span_from || hb.span_to < ha.span_from) continue;
            }
            const double gap = dist_shape_shape(sa, hb.shape());
            const bool swap = gerber_hole_key(j) < gerber_hole_key(i);
            const std::size_t first_idx = swap ? j : i;
            const std::size_t second_idx = swap ? i : j;
            if (hmetas[i].kind == FabHoleClass::Pth || hmetas[j].kind == FabHoleClass::Pth) {
                if (profile.pth_to_hole_um > 0.0 && gap < profile.pth_to_hole_um - kGeomEpsUm) {
                    FabLimitFinding f;
                    f.code = fab_finding_code_name(FabFindingCode::PthToHole);
                    f.layer = res.job.copper_layer_names.empty() ? "F.Cu" : res.job.copper_layer_names.front();
                    f.x_um = 0.5 * (ha.start_um.x + hb.start_um.x);
                    f.y_um = 0.5 * (ha.start_um.y + hb.start_um.y);
                    f.measured_um = std::max(0.0, gap);
                    f.limit_um = profile.pth_to_hole_um;
                    f.hole_class = "pth";
                    f.subject = hmetas[first_idx].subject;
                    f.other = hmetas[second_idx].subject;
                    f.message = "Component PTH hole wall-to-hole clearance below profile limit";
                    report.hard_limit_findings.push_back(std::move(f));
                }
            } else if (hmetas[i].kind == FabHoleClass::Via && hmetas[j].kind == FabHoleClass::Via) {
                if (profile.via_to_via_um > 0.0 && gap < profile.via_to_via_um - kGeomEpsUm) {
                    FabLimitFinding f;
                    f.code = fab_finding_code_name(FabFindingCode::ViaToVia);
                    f.layer = res.job.copper_layer_names.empty() ? "F.Cu" : res.job.copper_layer_names.front();
                    f.x_um = 0.5 * (ha.start_um.x + hb.start_um.x);
                    f.y_um = 0.5 * (ha.start_um.y + hb.start_um.y);
                    f.measured_um = std::max(0.0, gap);
                    f.limit_um = profile.via_to_via_um;
                    f.hole_class = "via";
                    f.subject = hmetas[first_idx].subject;
                    f.other = hmetas[second_idx].subject;
                    f.message = "Via hole wall-to-via hole wall clearance below profile limit";
                    report.hard_limit_findings.push_back(std::move(f));
                }
            }
        }
    }

    // Hole-to-copper clearances on Gerber islands (outer and inner).
    for (std::size_t hi = 0; hi < res.holes.size(); ++hi) {
        const auto& h = res.holes[hi];
        const auto& hm = hmetas[hi];
        const Box hbox = h.shape().bbox();
        for (int li = 0; li < copper_count; ++li) {
            if (h.span_from >= 0 && h.span_to >= h.span_from && (li < h.span_from || li > h.span_to)) continue;
            const bool is_inner = (li > 0 && li < copper_count - 1);
            double limit = 0.0;
            std::string code;
            if (hm.kind == FabHoleClass::Npth) {
                limit = profile.npth_to_copper_um;
                code = fab_finding_code_name(FabFindingCode::NpthToCopper);
            } else if (hm.kind == FabHoleClass::Pth) {
                limit = is_inner ? profile.pth_to_copper_inner_um : profile.pth_to_copper_outer_um;
                code = fab_finding_code_name(is_inner ? FabFindingCode::PthToCopperInner
                                                      : FabFindingCode::PthToCopperOuter);
            } else {
                limit = profile.via_to_copper_um;
                code = fab_finding_code_name(FabFindingCode::ViaToCopper);
            }
            if (!(limit > 0.0)) continue;

            double worst_gap = limit;
            int worst_isl_id = -1;
            std::string layer_name =
                static_cast<std::size_t>(li) < res.job.copper_layer_names.size()
                    ? res.job.copper_layer_names[static_cast<std::size_t>(li)]
                    : ("L" + std::to_string(li + 1));

            for (const auto ii : island_boxes.query(hbox, limit)) {
                const auto& isl = res.islands[ii];
                if (isl.layer_index != li) continue;
                if (hm.kind != FabHoleClass::Npth && hole_group[hi] >= 0 && island_group[ii] == hole_group[hi]) {
                    continue;
                }
                if (!boxes_within(hbox, isl.bbox_um, limit)) continue;
                const double gap = hole_to_island_distance(h, hbox, isl);
                if (gap < worst_gap - kGeomEpsUm) {
                    worst_gap = gap;
                    worst_isl_id = isl.id;
                    layer_name = isl.layer_name;
                }
            }
            if (worst_isl_id >= 0) {
                FabLimitFinding f;
                f.code = code;
                f.layer = layer_name;
                f.x_um = h.start_um.x;
                f.y_um = h.start_um.y;
                f.measured_um = std::max(0.0, worst_gap);
                f.limit_um = limit;
                f.hole_class = fab_hole_class_name(hm.kind);
                f.subject = hm.subject;
                f.other = "island#" + std::to_string(worst_isl_id);
                f.message = "Hole wall-to-copper clearance below profile limit";
                report.hard_limit_findings.push_back(std::move(f));
            }
        }
    }

    // Same-layer copper-to-copper minimum spacing between distinct physical groups.
    if (profile.min_copper_spacing_um > 0.0) {
        for (std::size_t i = 0; i < res.islands.size(); ++i) {
            const auto& ia = res.islands[i];
            for (const auto j : island_boxes.query(ia.bbox_um, profile.min_copper_spacing_um, i + 1)) {
                const auto& ib = res.islands[j];
                if (ia.layer_index != ib.layer_index) continue;
                if (island_group[i] >= 0 && island_group[i] == island_group[j]) continue;
                if (!boxes_within(ia.bbox_um, ib.bbox_um, profile.min_copper_spacing_um)) continue;
                const ClosestPairResult cp = island_to_island_distance(ia, ib, profile.min_copper_spacing_um);
                if (cp.dist_um < profile.min_copper_spacing_um - kGeomEpsUm) {
                    FabLimitFinding f;
                    const bool touching = cp.dist_um <= 0.0;
                    f.code = fab_finding_code_name(touching ? FabFindingCode::CopperTouching : FabFindingCode::CopperSpacingViolation);
                    f.layer = ia.layer_name;
                    f.x_um = cp.mid_um.x;
                    f.y_um = cp.mid_um.y;
                    f.measured_um = std::max(0.0, cp.dist_um);
                    f.limit_um = profile.min_copper_spacing_um;
                    f.subject = "island#" + std::to_string(ia.id);
                    f.other = "island#" + std::to_string(ib.id);
                    f.message = touching ? "Copper from two separate groups touches"
                                         : "Copper-to-copper spacing between distinct physical groups below profile limit";
                    report.hard_limit_findings.push_back(std::move(f));
                }
            }
        }
    }

    audit_gerber_plated_slots(res, profile, report);

    for (const auto& [lim_name, lim_val] :
         {std::pair{"min_track_width", profile.min_track_width_um},
          std::pair{"min_copper_spacing", profile.min_copper_spacing_um},
          std::pair{"pth_to_copper_outer", profile.pth_to_copper_outer_um},
          std::pair{"pth_to_copper_inner", profile.pth_to_copper_inner_um},
          std::pair{"npth_to_copper", profile.npth_to_copper_um},
          std::pair{"pth_to_hole", profile.pth_to_hole_um},
          std::pair{"via_to_via", profile.via_to_via_um},
          std::pair{"via_to_copper", profile.via_to_copper_um},
          std::pair{"min_via_drill", profile.min_via_drill_um},
          std::pair{"min_via_pad", profile.min_via_pad_um},
          std::pair{"min_pth_annular_ring", profile.min_pth_annular_ring_um}}) {
        if (!(lim_val > 0.0)) {
            report.limits_not_checked.push_back({lim_name, false, 0, "The profile gives no value"});
        }
    }

    for (const auto& [limit, value] : {std::pair{"min_via_annular_ring", profile.min_via_annular_ring_um},
                                       std::pair{"min_copper_to_routed_edge", profile.min_copper_to_routed_edge_um},
                                       std::pair{"min_copper_to_vcut_edge", profile.min_copper_to_vcut_edge_um}}) {
        report.limits_not_checked.push_back(
            {limit, false, 0, value ? "The Gerber audit does not make this check" : "The profile gives no value"});
    }

    sort_findings(report);
    return report;
}

FabProfileAuditReport audit_gerber_fab_profile(const GerberReadResult& res) {
    return detail::audit_gerber_with_connectivity(res, build_gerber_physical_connectivity(res), nullptr);
}

FabProfileAuditReport audit_gerber_fab_profile(const GerberReadResult& res, const FabCapabilityProfile& profile) {
    return detail::audit_gerber_with_connectivity(res, build_gerber_physical_connectivity(res), &profile);
}

// ---------------------------------------------------------------------------
// 4. Deterministic JSON Serializer
// ---------------------------------------------------------------------------

std::string format_fab_profile_audit_json(const FabProfileAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    const std::vector<std::string> unchecked = report.unchecked_limit_names();

    o << "{\"profile\":{\"id\":";
    write_json_str(o, report.profile.id);
    o << ",\"source\":";
    write_json_str(o, report.profile.source.empty() ? "built-in" : report.profile.source);
    o << ",\"version\":";
    write_json_str(o, report.profile.version);
    o << ",\"copper_layers\":";
    write_json_str(o, report.profile.layer_scope);
    o << ",\"outer_copper_oz\":" << report.profile.outer_copper_oz;
    o << ",\"copper_assumed\":" << (report.copper_assumed ? "true" : "false");
    o << ",\"condition_mismatch\":" << (report.condition_mismatch() ? "true" : "false");
    o << ",\"sources\":{";
    for (std::size_t i = 0; i < report.profile.sources.size(); ++i) {
        const auto& source = report.profile.sources[i];
        if (i) o << ',';
        write_json_str(o, source.limit);
        o << ":{\"page\":";
        write_json_str(o, source.page);
        o << ",\"read_on\":";
        write_json_str(o, source.read_on);
        o << ",\"conditions\":";
        write_json_str(o, source.conditions);
        o << ",\"confirmed\":" << (source.confirmed ? "true" : "false") << "}";
    }
    o << '}';
    o << ",\"effective_date\":";
    write_json_str(o, report.profile.effective_date);
    o << ",\"description\":";
    write_json_str(o, report.profile.description);
    o << ",\"price_disclaimer\":";
    write_json_str(o, report.profile.price_disclaimer);
    o << ",\"is_live_price_quote\":false";
    o << ",\"via_protection\":{\"types\":[";
    for (std::size_t i = 0; i < report.profile.via_protection_types.size(); ++i) {
        if (i) o << ',';
        write_json_str(o, via_protection_type_name(report.profile.via_protection_types[i]));
    }
    o << "],\"confirmed\":" << (report.profile.via_protection_confirmed ? "true" : "false") << ",\"source\":";
    write_json_str(o, report.profile.via_protection_source);
    o << '}';
    o << ",\"limits_um\":{\"min_track_width\":";
    write_json_num(o, report.profile.min_track_width_um, 2);
    if (report.profile.min_surface_pad_width_um) {
        o << ",\"min_surface_pad_width\":";
        write_json_num(o, *report.profile.min_surface_pad_width_um, 2);
    }
    o << ",\"min_copper_spacing\":";
    write_json_num(o, report.profile.min_copper_spacing_um, 2);
    o << ",\"pth_to_copper_outer\":";
    write_json_num(o, report.profile.pth_to_copper_outer_um, 2);
    o << ",\"pth_to_copper_inner\":";
    write_json_num(o, report.profile.pth_to_copper_inner_um, 2);
    o << ",\"npth_to_copper\":";
    write_json_num(o, report.profile.npth_to_copper_um, 2);
    o << ",\"pth_to_hole\":";
    write_json_num(o, report.profile.pth_to_hole_um, 2);
    o << ",\"via_to_via\":";
    write_json_num(o, report.profile.via_to_via_um, 2);
    o << ",\"via_to_copper\":";
    write_json_num(o, report.profile.via_to_copper_um, 2);
    o << ",\"min_via_drill\":";
    write_json_num(o, report.profile.min_via_drill_um, 2);
    o << ",\"min_via_pad\":";
    write_json_num(o, report.profile.min_via_pad_um, 2);
    o << ",\"min_pth_annular_ring\":";
    write_json_num(o, report.profile.min_pth_annular_ring_um, 2);
    for (const auto& [limit, value] : {std::pair{"min_via_annular_ring", report.profile.min_via_annular_ring_um},
                                       std::pair{"min_copper_to_routed_edge", report.profile.min_copper_to_routed_edge_um},
                                       std::pair{"min_copper_to_vcut_edge", report.profile.min_copper_to_vcut_edge_um},
                                       std::pair{"min_plated_slot_width", report.profile.min_plated_slot_width_um}}) {
        o << ",\"" << limit << "\":";
        if (value) write_json_num(o, *value, 2);
        else o << "null";
    }
    o << ",\"small_via_drill_surcharge\":";
    write_json_num(o, report.profile.small_via_drill_surcharge_um, 2);
    o << ",\"small_via_mid_drill_max\":";
    write_json_num(o, report.profile.small_via_mid_drill_max_um, 2);
    o << ",\"small_via_mid_pad_min\":";
    write_json_num(o, report.profile.small_via_mid_pad_min_um, 2);
    o << "},\"limits_ratio\":{\"min_plated_slot_length_ratio\":";
    if (report.profile.min_plated_slot_length_ratio) write_json_num(o, *report.profile.min_plated_slot_length_ratio, 4);
    else o << "null";
    o << "},\"unconfirmed_limits\":[";
    bool first_unconfirmed = true;
    for (const auto& lim : report.profile.unconfirmed_limits) {
        if (!first_unconfirmed) o << ',';
        first_unconfirmed = false;
        write_json_str(o, lim);
    }
    o << "]},\"summary\":{\"pth_holes_checked\":" << report.pth_holes_checked
      << ",\"via_holes_checked\":" << report.via_holes_checked
      << ",\"npth_holes_checked\":" << report.npth_holes_checked
      << ",\"track_widths_checked\":" << report.track_widths_checked
      << ",\"spacing_objects_checked\":" << report.spacing_objects_checked
      << ",\"board_edges_checked\":" << report.board_edges_checked
      << ",\"all_limits_checked\":" << ((report.limits_not_checked.empty() && unchecked.empty()) ? "true" : "false")
      << ",\"unchecked_limit_count\":" << unchecked.size()
      << ",\"hard_limit_count\":" << report.hard_limit_findings.size()
      << ",\"confirmed_limit_failures\":" << report.board_limit_failures()
      << ",\"surcharge_count\":" << report.surcharge_findings.size()
      << ",\"hard_limits_passed\":" << (report.hard_limits_passed() ? "true" : "false")
      << ",\"has_surcharges\":" << (report.has_surcharges() ? "true" : "false")
      << ",\"via_protection_checked\":" << (report.via_protection_checked ? "true" : "false")
      << ",\"via_protection_count\":" << report.via_protection_findings.size() << "}";

    o << ",\"unchecked_limits\":[";
    for (std::size_t i = 0; i < unchecked.size(); ++i) {
        if (i) o << ',';
        write_json_str(o, unchecked[i]);
    }
    o << "],\"limits_not_checked\":[";
    for (std::size_t i = 0; i < report.limits_not_checked.size(); ++i) {
        const auto& g = report.limits_not_checked[i];
        if (i) o << ',';
        o << "{\"limit\":";
        write_json_str(o, g.limit);
        o << ",\"partial\":" << (g.partial ? "true" : "false") << ",\"count\":" << g.count << ",\"reason\":";
        write_json_str(o, g.reason);
        o << '}';
    }
    o << "],\"hard_limit_findings\":[";
    for (std::size_t i = 0; i < report.hard_limit_findings.size(); ++i) {
        const auto& f = report.hard_limit_findings[i];
        if (i) o << ',';
        o << "{\"code\":";
        write_json_str(o, f.code);
        o << ",\"category\":";
        write_json_str(o, f.category);
        o << ",\"layer\":";
        write_json_str(o, f.layer);
        o << ",\"x_um\":";
        write_json_num(o, f.x_um, 4);
        o << ",\"y_um\":";
        write_json_num(o, f.y_um, 4);
        o << ",\"measured_um\":";
        write_json_num(o, f.measured_um, 4);
        o << ",\"limit_um\":";
        write_json_num(o, f.limit_um, 4);
        o << ",\"hole_class\":";
        write_json_str(o, f.hole_class);
        o << ",\"subject\":";
        write_json_str(o, f.subject);
        o << ",\"other\":";
        write_json_str(o, f.other);
        o << ",\"confirmed\":" << (report.profile.finding_confirmed(f.code) ? "true" : "false");
        o << ",\"message\":";
        write_json_str(o, f.message);
        o << '}';
    }
    o << ']';

    o << ",\"surcharge_findings\":[";
    for (std::size_t i = 0; i < report.surcharge_findings.size(); ++i) {
        const auto& s = report.surcharge_findings[i];
        if (i) o << ',';
        o << "{\"code\":";
        write_json_str(o, s.code);
        o << ",\"category\":";
        write_json_str(o, s.category);
        o << ",\"process_option\":";
        write_json_str(o, s.process_option);
        o << ",\"layer\":";
        write_json_str(o, s.layer);
        o << ",\"x_um\":";
        write_json_num(o, s.x_um, 4);
        o << ",\"y_um\":";
        write_json_num(o, s.y_um, 4);
        o << ",\"drill_um\":";
        write_json_num(o, s.drill_um, 4);
        o << ",\"pad_um\":";
        write_json_num(o, s.pad_um, 4);
        o << ",\"declared_in_board\":" << (s.declared_in_board ? "true" : "false");
        o << ",\"subject\":";
        write_json_str(o, s.subject);
        o << ",\"overlap_target\":";
        write_json_str(o, s.overlap_target);
        o << ",\"message\":";
        write_json_str(o, s.message);
        o << '}';
    }
    o << ']';

    o << ",\"via_protection_findings\":[";
    for (std::size_t i = 0; i < report.via_protection_findings.size(); ++i) {
        const auto& f = report.via_protection_findings[i];
        if (i) o << ',';
        o << "{\"code\":";
        write_json_str(o, f.code);
        o << ",\"type\":";
        write_json_str(o, f.type);
        o << ",\"x_um\":";
        write_json_num(o, f.x_um, 4);
        o << ",\"y_um\":";
        write_json_num(o, f.y_um, 4);
        o << ",\"subject\":";
        write_json_str(o, f.subject);
        o << ",\"overlap_target\":";
        write_json_str(o, f.overlap_target);
        o << ",\"message\":";
        write_json_str(o, f.message);
        o << '}';
    }
    o << ']';

    o << ",\"eroded_connectivity\":";
    if (!report.eroded_connectivity) {
        o << "null";
    } else {
        const auto& ec = *report.eroded_connectivity;
        o << "{\"min_track_width_um\":";
        write_json_num(o, ec.min_track_width_um, 2);
        o << ",\"erosion_radius_um\":";
        write_json_num(o, ec.erosion_radius_um, 2);
        o << ",\"passed\":" << (ec.passed() ? "true" : "false");
        o << ",\"eroded_island_count\":" << ec.eroded_islands.size();
        o << ",\"eroded_group_count\":" << ec.eroded_groups.size();
        o << ",\"sliver_findings\":[";
        for (std::size_t i = 0; i < ec.sliver_findings.size(); ++i) {
            const auto& sf = ec.sliver_findings[i];
            if (i) o << ',';
            o << "{\"code\":";
            write_json_str(o, sf.code);
            o << ",\"layer\":";
            write_json_str(o, sf.layer);
            o << ",\"layer_index\":" << sf.layer_index;
            o << ",\"x_um\":";
            write_json_num(o, sf.x_um, 4);
            o << ",\"y_um\":";
            write_json_num(o, sf.y_um, 4);
            o << ",\"measured_width_um\":";
            write_json_num(o, sf.measured_width_um, 4);
            o << ",\"min_track_width_um\":";
            write_json_num(o, sf.min_track_width_um, 4);
            o << ",\"nominal_island_id\":" << sf.nominal_island_id;
            o << ",\"nominal_group_id\":" << sf.nominal_group_id;
            o << ",\"eroded_group_a\":" << sf.eroded_group_a;
            o << ",\"eroded_group_b\":" << sf.eroded_group_b;
            o << ",\"message\":";
            write_json_str(o, sf.message);
            o << '}';
        }
        o << "],\"eroded_islands\":[";
        for (std::size_t i = 0; i < ec.eroded_islands.size(); ++i) {
            const auto& ei = ec.eroded_islands[i];
            if (i) o << ',';
            o << "{\"id\":" << ei.id << ",\"nominal_island_id\":" << ei.nominal_island_id
              << ",\"eroded_group_id\":" << ei.eroded_group_id << ",\"layer_index\":" << ei.layer_index
              << ",\"layer_name\":";
            write_json_str(o, ei.layer_name);
            o << ",\"area_um2\":";
            write_json_num(o, ei.area_um2, 4);
            o << ",\"bbox_um\":";
            write_json_box(o, ei.bbox_um);
            o << ",\"outer_um\":";
            write_json_ring(o, ei.outer_um);
            o << ",\"holes_um\":[";
            for (std::size_t hi = 0; hi < ei.holes_um.size(); ++hi) {
                if (hi) o << ',';
                write_json_ring(o, ei.holes_um[hi]);
            }
            o << "]}";
        }
        o << "],\"eroded_groups\":[";
        for (std::size_t i = 0; i < ec.eroded_groups.size(); ++i) {
            const auto& eg = ec.eroded_groups[i];
            if (i) o << ',';
            o << "{\"id\":" << eg.id << ",\"eroded_island_ids\":";
            write_json_int_vec(o, eg.eroded_island_ids);
            o << ",\"nominal_island_ids\":";
            write_json_int_vec(o, eg.nominal_island_ids);
            o << ",\"hole_indices\":";
            write_json_int_vec(o, eg.hole_indices);
            o << ",\"layer_indices\":";
            write_json_int_vec(o, eg.layer_indices);
            o << ",\"total_area_um2\":";
            write_json_num(o, eg.total_area_um2, 4);
            o << ",\"bbox_um\":";
            write_json_box(o, eg.bbox_um);
            o << '}';
        }
        o << "]}";
    }

    o << ",\"plated_slots\":";
    if (!report.plated_slots) {
        o << "null";
    } else {
        const auto& ps = *report.plated_slots;
        o << "{\"straight_plated_checked\":" << ps.straight_plated_checked
          << ",\"excluded_round_holes\":" << ps.excluded_round_holes
          << ",\"excluded_unplated_slots\":" << ps.excluded_unplated_slots
          << ",\"unassessed_count\":" << ps.unassessed_count
          << ",\"breach_count\":" << ps.breach_count
          << ",\"confirmed_breach_count\":" << ps.confirmed_breach_count
          << ",\"limit_statuses\":[";
        for (std::size_t i = 0; i < ps.limit_statuses.size(); ++i) {
            const auto& st = ps.limit_statuses[i];
            if (i) o << ',';
            o << "{\"limit\":";
            write_json_str(o, st.limit);
            o << ",\"status\":";
            write_json_str(o, st.status);
            o << ",\"value\":";
            if (st.value) write_json_num(o, *st.value, 6);
            else o << "null";
            o << ",\"page\":";
            write_json_str(o, st.page);
            o << ",\"read_on\":";
            write_json_str(o, st.read_on);
            o << ",\"conditions\":";
            write_json_str(o, st.conditions);
            o << '}';
        }
        o << "],\"assessed_slots\":[";
        for (std::size_t i = 0; i < ps.assessed_slots.size(); ++i) {
            const auto& s = ps.assessed_slots[i];
            if (i) o << ',';
            o << "{\"file\":";
            write_json_str(o, s.file);
            o << ",\"tool_id\":" << s.tool_id << ",\"start_um\":[";
            write_json_num(o, s.start_um.x, 4);
            o << ',';
            write_json_num(o, s.start_um.y, 4);
            o << "],\"end_um\":[";
            write_json_num(o, s.end_um.x, 4);
            o << ',';
            write_json_num(o, s.end_um.y, 4);
            o << "],\"center_um\":[";
            write_json_num(o, s.center_um.x, 4);
            o << ',';
            write_json_num(o, s.center_um.y, 4);
            o << "],\"width_um\":";
            write_json_num(o, s.width_um, 4);
            o << ",\"travel_um\":";
            write_json_num(o, s.travel_um, 4);
            o << ",\"overall_length_um\":";
            write_json_num(o, s.overall_length_um, 4);
            o << ",\"length_to_width_ratio\":";
            write_json_num(o, s.length_to_width_ratio, 6);
            o << ",\"min_width_um\":";
            if (s.min_width_um) write_json_num(o, *s.min_width_um, 4);
            else o << "null";
            o << ",\"min_length_ratio\":";
            if (s.min_length_ratio) write_json_num(o, *s.min_length_ratio, 6);
            else o << "null";
            o << ",\"min_overall_length_um\":";
            if (s.min_overall_length_um) write_json_num(o, *s.min_overall_length_um, 4);
            else o << "null";
            o << ",\"width_breached\":" << (s.width_breached ? "true" : "false")
              << ",\"width_confirmed\":" << (s.width_confirmed ? "true" : "false")
              << ",\"ratio_breached\":" << (s.ratio_breached ? "true" : "false")
              << ",\"ratio_confirmed\":" << (s.ratio_confirmed ? "true" : "false")
              << ",\"width_source\":";
            write_json_str(o, s.width_source);
            o << ",\"ratio_source\":";
            write_json_str(o, s.ratio_source);
            o << '}';
        }
        o << "],\"unassessed_slots\":[";
        for (std::size_t i = 0; i < ps.unassessed_slots.size(); ++i) {
            const auto& u = ps.unassessed_slots[i];
            if (i) o << ',';
            o << "{\"file\":";
            write_json_str(o, u.file);
            o << ",\"tool_id\":" << u.tool_id << ",\"start_um\":[";
            write_json_num(o, u.start_um.x, 4);
            o << ',';
            write_json_num(o, u.start_um.y, 4);
            o << "],\"end_um\":[";
            write_json_num(o, u.end_um.x, 4);
            o << ',';
            write_json_num(o, u.end_um.y, 4);
            o << "],\"center_um\":[";
            write_json_num(o, u.center_um.x, 4);
            o << ',';
            write_json_num(o, u.center_um.y, 4);
            o << "],\"width_um\":";
            write_json_num(o, u.width_um, 4);
            o << ",\"plating\":";
            write_json_str(o, u.plating);
            o << ",\"cut_kind\":";
            write_json_str(o, u.cut_kind);
            o << ",\"move_count\":" << u.move_count << ",\"has_arc\":" << (u.has_arc ? "true" : "false")
              << ",\"reason\":";
            write_json_str(o, u.reason);
            o << ",\"message\":";
            write_json_str(o, u.message);
            o << '}';
        }
        o << "]}";
    }
    o << '}';
    return o.str();
}

}  // namespace kr
