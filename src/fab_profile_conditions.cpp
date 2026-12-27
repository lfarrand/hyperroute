// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_profile_audit.hpp"

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

#include "kr/copperhead_parity.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr::detail {

void describe_fab_profile(FabCapabilityProfile& p) {
    constexpr const char* jlc = "https://jlcpcb.com/capabilities/pcb-capabilities";
    constexpr const char* jlc_order = "https://jlcpcb.com/help/article/instructions-for-ordering";
    constexpr const char* hdi = "https://jlcpcb.com/help/article/hdi-pcb-capabilities-faq";
    constexpr const char* osh_kicad = "https://docs.oshpark.com/design-tools/kicad/kicad-design-rules/";
    constexpr const char* reviewed = "2026-12-26";
    const bool osh = p.id.starts_with("oshpark_");
    const bool four = p.id == "oshpark_4l";
    const bool legacy_hdi = p.id == "jlcpcb_8l_hdi";
    const bool two_layer_jlc =
        !osh && (p.id == "2026-standard-2layer" || p.id == "jlcpcb_2l_standard" || p.id == "jlcpcb_2l_2oz");
    const char* service = !osh ? jlc : four ? "https://docs.oshpark.com/services/four-layer/"
                                            : "https://docs.oshpark.com/services/two-layer/";
    p.version = "2026-12-26.1";
    if (p.id == "2026-standard-multilayer") p.layer_scope = "3 or more";
    else if (p.id == "2026-standard-2layer" || p.id == "jlcpcb_2l_standard") p.layer_scope = "1 or 2";
    else {
        for (const auto& spec : builtin_fab_profiles())
            if (spec.name == p.id) p.layer_scope = std::to_string(spec.expected_copper_layers);
    }

    // The date is the date read. Several pages have no publication date. Keep the
    // revision of the numeric table (effective_date) separate from both.
    const auto add = [&](const char* name, const char* page, const std::string& condition, bool confirmed = true,
                         const char* read_on = "2026-12-25") {
        p.sources.push_back({name, page, read_on, condition, confirmed});
    };
    const auto weight = std::to_string(p.outer_copper_oz) + " oz outer copper";
    for (const auto* name : {"min_track_width", "min_copper_spacing"}) {
        if (legacy_hdi)
            add(name, hdi, "HyperRoute 5b77f97ae (2026-12-20) used 75 um. JLCPCB specifies 3 mil (76.2 um) on inner "
                "and outer layers. The 2.7 mil process for tight spaces costs more", false, reviewed);
        else
            add(name, service, weight + (four ? ", 0.5 oz inner" : "") + ", standard geometry outside BGA exceptions");
    }
    // Item 330 copied the hole limits and price estimates from the two reference profiles of item 190.
    std::string inherited;
    if (osh) {
        inherited = four ? "From 2026-standard-multilayer at 74abc2bc8 (2026-12-20). "
                         : "From 2026-standard-2layer at 74abc2bc8 (2026-12-20). ";
        const auto generic = inherited + "OSH Park gives a general KiCad copper-to-hole clearance of 127 um";
        const auto inner = inherited + "OSH Park requires 254 um from plated drills to inner copper only";
        const auto holes = inherited + "OSH Park recommends 127 um between holes without a separate hole class";
        add("pth_to_copper_outer", osh_kicad, generic, false, reviewed);
        add("pth_to_copper_inner", service, four ? inner : inherited + "Two layers have no inner copper", false, reviewed);
        add("npth_to_copper", osh_kicad, generic, false, reviewed);
        add("pth_to_hole", service, holes, false, reviewed);
        add("via_to_via", service, holes, false, reviewed);
        add("via_to_copper", four ? service : osh_kicad, four ? inner : generic, false, reviewed);
    } else {
        for (const auto* name : {"pth_to_copper_outer", "pth_to_copper_inner", "npth_to_copper", "pth_to_hole",
                                 "via_to_via", "via_to_copper"})
            add(name, jlc, "Hole wall to track or hole wall. Inner PTH clearance only on inner layers");
    }
    add("min_via_drill", service, osh ? "Minimum drill size" : "2+ layers, excluding thin ENIG/OSP special process");
    if (osh)
        add("min_via_pad", osh_kicad,
            four ? "4 layers, minimum via diameter 18 mil" : "2 layers, minimum via diameter 20 mil", true, reviewed);
    else
        add("min_via_pad", service, "2+ layers, excluding thin ENIG/OSP special process");
    add("min_via_annular_ring", service, osh ? "Plated drill" : "2+ layers, half the required diameter difference");
    if (osh)
        add("min_pth_annular_ring", "https://docs.oshpark.com/submitting-orders/drill-specs/",
            inherited + (four ? "OSH Park gives a 4 mil ring" : "OSH Park gives a 5 mil ring"), false, reviewed);
    else
        add("min_pth_annular_ring", jlc, "2+ layers, component PTH, " + weight);
    add("min_copper_to_routed_edge", service, osh ? "Nominal board edge" : "Routed board edge");
    if (p.min_copper_to_vcut_edge_um) add("min_copper_to_vcut_edge", service, "V-cut edge, thickness at least 0.6 mm");
    if (!osh) {
        if (two_layer_jlc) {
            add("min_plated_slot_width", jlc_order,
                "2 layers, plated slot minimum width 0.50 mm; agrees with https://jlcpcb.com/capabilities/pcb-capabilities",
                true);
        } else {
            add("min_plated_slot_width", jlc,
                "Conflicting supplier limits: capability table lists 0.35 mm for multilayer while adjacent text and "
                "ordering guide section 4 state 0.50 mm; unassessed until confirmed",
                false);
        }
        add("min_plated_slot_length_ratio", jlc_order,
            "Section 4 ordering minimum: plated slot overall length at least twice width (equality passes). "
            "Blog design guidance of 21 July 2026 prefers 2.5",
            true);
    }
    for (const auto* name : {"small_via_drill_surcharge", "small_via_mid_drill_max", "small_via_mid_pad_min"}) {
        if (osh)
            add(name, "https://docs.oshpark.com/services/", inherited + "Price estimate only. OSH Park lists "
                "prototype prices per square inch for three boards and gives no via surcharge threshold", false, reviewed);
        else
            add(name, jlc, "Price estimate only (74abc2bc8, 2026-12-20). JLCPCB lists 0.10 and 0.15 mm drills with "
                "any pad, or 0.20 and 0.25 mm drills with pads below 0.45 mm. The profile extends these sizes to ranges. "
                "See https://jlcpcb.com/help/article/in-what-cases-will-there-be-charged-extra section 4", false, reviewed);
    }
    add("via_protection", osh ? service : "https://jlcpcb.com/help/article/pcb-via-covering",
        osh ? "Tenting offered, filled and plated unavailable. Full IPC list unconfirmed"
            : "Process types only. Check drill size, openings and pad distance before ordering", p.via_protection_confirmed);
}

std::string gerber_profile_layer_mismatch(const GerberReadResult& res, const FabCapabilityProfile& profile) {
    // The reader can find more copper indices than the manifest declares. Neither
    // a known job count nor the reconstructed stack may contradict the selection.
    const int declared = res.job.copper_layer_count;
    const int reconstructed = static_cast<int>(res.board.layers.size());
    if (profile.is_user_supplied()) {
        if (profile.expected_copper_layers <= 0) return {};
        const auto check_count = [&](int count) -> std::string {
            if (count <= 0 || count == profile.expected_copper_layers) return {};
            return "user-supplied limits file requires " + std::to_string(profile.expected_copper_layers) +
                   " copper layers, but the Gerber package has " + std::to_string(count);
        };
        auto reason = check_count(declared);
        if (reason.empty() && reconstructed != declared) reason = check_count(reconstructed);
        return reason;
    }
    const auto mismatch = [&](int count) -> std::string {
        if (count <= 0) return {};
        const auto selected = select_fab_profile_for_layers(count, profile.id);
        return selected.code == "dru.fab_profile_layer_mismatch" ? selected.reason : std::string{};
    };
    auto reason = mismatch(declared);
    if (reason.empty() && reconstructed != declared) reason = mismatch(reconstructed);
    return reason;
}

void check_fab_conditions(const KiCadPcb& pcb, FabProfileAuditReport& report) {
    const auto& p = report.profile;
    const auto layers = pcb.copper_layer_names();
    if (p.is_user_supplied()) {
        if (p.expected_copper_layers > 0 && !layers.empty() &&
            static_cast<int>(layers.size()) != p.expected_copper_layers) {
            report.layer_mismatch = true;
            report.limits_not_checked.push_back(
                {"profile", false, 0,
                 "user-supplied limits file requires " + std::to_string(p.expected_copper_layers) +
                     " copper layers, but the board has " + std::to_string(layers.size())});
            return;
        }
        if (p.outer_copper_oz == 0) return;
    } else {
        if (p.outer_copper_oz == 0) return;
        const auto selected = select_fab_profile_for_layers(static_cast<int>(layers.size()), p.id);
        if (selected.code == "dru.fab_profile_layer_mismatch") {
            report.layer_mismatch = true;
            report.limits_not_checked.push_back({"profile", false, 0, selected.reason});
            return;
        }
    }
    // Compare stated nominal thicknesses, never choose a different profile. A missing
    // thickness leaves the profile's stated assumption in force. Do not round to a
    // nearby weight or mistake OSH Park's plated outer copper for heavier foil.
    report.copper_assumed = layers.empty() || std::any_of(layers.begin(), layers.end(), [&](const auto& name) {
        const auto* cu = pcb.stackup.find_copper(name);
        return !cu || !cu->thickness_um;
    });
    for (const auto& layer : pcb.stackup.copper_layers) {
        if (!layer.thickness_um) continue;
        const double um = *layer.thickness_um;
        const auto is = [um](double nominal) { return std::abs(um - nominal) < 1e-6; };
        const bool outer = layer.canonical_name == "F.Cu" || layer.canonical_name == "B.Cu";
        const bool osh4 = p.id == "oshpark_4l";
        if (outer && (is(35.0 * p.outer_copper_oz) || (osh4 && is(43.2)) || (p.id == "oshpark_2l" && is(35.6)))) continue;
        if (!outer && (is(17.5) || (!osh4 && is(35.0)))) continue;
        std::ostringstream reason;
        reason.imbue(std::locale::classic());
        reason << p.id << " requires ";
        if (outer) reason << p.outer_copper_oz << " oz outer copper";
        else reason << (osh4 ? "0.5" : "0.5 or 1") << " oz inner copper";
        reason << ", but " << layer.canonical_name << " specifies " << um << " um";
        report.copper_mismatch = true;
        for (const auto* key : {"min_track_width", "min_copper_spacing", "min_pth_annular_ring"})
            report.limits_not_checked.push_back({key, false, 0, reason.str()});
        return;
    }
}

}  // namespace kr::detail
