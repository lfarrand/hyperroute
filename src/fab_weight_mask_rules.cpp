// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_weight_mask_rules.hpp"

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

#include "kr/layout_checks.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {
namespace {

// Sources and process conditions in docs/research/pcb-design-advice-2026-12-23/jlcpcb/REPORT.md.
// Würth BASIC, April 2023, standard spacing for STARTING foil. Advanced is a
// separate service. A minimum possible width is not a spacing recommendation.
struct BasicRow {
    double oz, outer_gap, inner_gap;
    std::optional<double> outer_width, inner_width;
};
constexpr BasicRow basic[] = {
    {0.5, 120, 100, std::nullopt, std::nullopt},
    {1, 180, 120, 120, 60},
    {2, 275, 180, 125, 125},
    {3, 390, 250, 150, 175},
};

// JLCPCB capabilities, read 2026-12-23. Mask values refer to pad spacing,
// not a guarantee of finished web width. No catch-all color, even at 2 oz.
struct MaskRow {
    std::string_view color;
    double one_oz, two_oz;
};
constexpr MaskRow masks[] = {
    {"green", 100, 200}, {"red", 100, 200}, {"yellow", 100, 200}, {"blue", 100, 200},
    {"purple", 100, 200}, {"black", 130, 200}, {"white", 130, 200},
};

bool outer(std::string_view layer) {
    return layer == "F.Cu" || layer == "B.Cu";
}

std::optional<double> foil(std::string_view profile, std::string_view layer, double um) {
    // Explicit finished-thickness aliases from check_fab_conditions. Never
    // round a measured foil to the closest published weight.
    if (outer(layer) && ((profile == "oshpark_4l" && um == 43.2) ||
                         (profile == "oshpark_2l" && um == 35.6))) return 1;
    if (!std::isfinite(um) || um <= 0) return std::nullopt;
    return um / 35.0;
}

}  // namespace

FabMargin FabThreshold::evaluate(double measured_um) const {
    if (!minimum_um || !std::isfinite(measured_um)) return FabMargin::Unknown;
    // Match the tolerance of the native copper and hole measurements.
    constexpr double eps_um = 1e-4;
    if (measured_um < *minimum_um - eps_um) return FabMargin::Fail;
    if (measured_um < preferred_um() - eps_um) return FabMargin::Warning;
    return FabMargin::Pass;
}

double FabThreshold::preferred_um() const {
    if (!minimum_um) return 0;
    return std::max(*minimum_um, recommended_um.value_or(0));
}

FabHoleMargins fab_hole_margins(const FabCapabilityProfile& profile) {
    FabHoleMargins margins;
    // The dated capability page specifies 0.35 mm from a component hole to
    // outer copper and a preferred via diameter 0.15 mm above the drill.
    if (!profile.is_user_supplied() && profile.limit_confirmed("pth_to_copper_outer")) {
        margins.pth_outer = {profile.pth_to_copper_outer_um, 350};
        margins.via_ring = {profile.min_via_annular_ring_um, 75};
    }
    return margins;
}

FabLayerRules fab_layer_rules(std::string_view profile, std::string_view layer,
                              std::optional<double> oz, std::string_view color) {
    FabLayerRules r;
    r.layer = layer;
    r.mask_color = color;
    for (char& c : r.mask_color)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if (!oz || !std::isfinite(*oz) || *oz <= 0) return r;
    r.copper_weight_oz = oz;
    const bool face = outer(layer);
    if (profile == "wuerth_basic") {
        r.source = "https://www.we-online.com/files/pdf1/basic-design-rules-0423-cbt-en.pdf";
        r.date = "2023-04";
        for (const auto& row : basic) {
            if (*oz != row.oz) continue;
            r.spacing.minimum_um = face ? row.outer_gap : row.inner_gap;
            r.width.minimum_um = face ? row.outer_width : row.inner_width;
        }
        return r;
    }

    const bool two = profile == "jlcpcb_2l_standard" || profile == "2026-standard-2layer" ||
                     profile == "jlcpcb_2l_2oz";
    const bool multi = profile == "jlcpcb_4l_standard" || profile == "jlcpcb_6l_standard" ||
                       profile == "2026-standard-multilayer";
    const bool osh4 = profile == "oshpark_4l";
    const bool osh = osh4 || profile == "oshpark_2l";
    const bool hdi = profile == "jlcpcb_8l_hdi";
    if ((!face && (two || profile == "oshpark_2l")) || (!two && !multi && !osh && !hdi)) return r;
    if (osh) {
        if (*oz != (osh4 && !face ? 0.5 : 1.0)) return r;
        r.source = osh4 ? "https://docs.oshpark.com/services/four-layer/"
                        : "https://docs.oshpark.com/services/two-layer/";
        r.date = "2026-12-25";
    } else {
        if ((*oz != 1 && *oz != 2) || (profile == "jlcpcb_2l_2oz" && *oz != 2) ||
            (hdi && *oz != 1)) return r;
        r.source = "https://jlcpcb.com/capabilities/pcb-capabilities";
        r.date = "2026-12-23";
        if (face) {
            for (const auto& mask : masks)
                if (mask.color == r.mask_color) r.mask_bridge.minimum_um = *oz == 1 ? mask.one_oz : mask.two_oz;
        }
        if (multi && *oz == 2) {
            r.width.minimum_um = r.spacing.minimum_um = 150;
            if (face) r.pth_ring.minimum_um = 254;
            return r;
        }
        if (face && *oz == 1) r.pth_ring.recommended_um = two ? 250 : 200;
    }
    // Reuse the dated limits and confirmation flags. In particular the HDI
    // width and spacing and OSH Park component rings are not confirmed.
    const auto p = lookup_fab_capability_profile(two && *oz == 2 ? "jlcpcb_2l_2oz" : profile);
    if (!p) return r;
    if (p->limit_confirmed("min_track_width")) r.width.minimum_um = p->min_track_width_um;
    if (p->limit_confirmed("min_copper_spacing")) r.spacing.minimum_um = p->min_copper_spacing_um;
    if (face && p->limit_confirmed("min_pth_annular_ring")) r.pth_ring.minimum_um = p->min_pth_annular_ring_um;
    return r;
}

FabLayerRules* FabWeightMaskAudit::find(std::string_view layer) {
    for (auto& row : layers)
        if (row.layer == layer) return &row;
    return nullptr;
}

FabWeightMaskAudit select_fab_weight_mask_rules(const KiCadPcb& pcb, std::string_view profile,
                                                const FabWeightMaskOptions& options) {
    FabWeightMaskAudit out;
    if (const auto p = lookup_fab_capability_profile(profile)) out.holes = fab_hole_margins(*p);
    const auto* setup = pcb.root.find("setup");
    const auto* stack = setup ? setup->find("stackup") : nullptr;
    auto layers = pcb.copper_layer_names();
    if (layers.empty()) layers = {"F.Cu", "B.Cu"};
    for (const auto& name : layers) {
        const auto* cu = pcb.stackup.find_copper(name);
        const bool stated = cu && cu->thickness_um;
        const auto oz = stated ? foil(profile, name, *cu->thickness_um) : options.copper_weight_oz;
        std::string_view color;
        if (stack && outer(name)) {
            const auto mask = name == "F.Cu" ? "F.Mask" : "B.Mask";
            for (const auto* layer : stack->find_all("layer")) {
                if (layer->size() < 2 || layer->atom_at(1) != mask) continue;
                if (const auto* c = layer->find("color"); c && c->size() == 2) color = c->atom_at(1);
            }
        }
        auto& row = out.layers.emplace_back(fab_layer_rules(profile, name, oz, color));
        row.supplied = !stated && oz.has_value();
    }
    return out;
}

FabProfileAuditReport audit_weighted_fab_profile(const KiCadPcb& pcb, FabCapabilityProfile profile,
                                                 FabWeightMaskAudit& audit) {
    audit.warnings.clear();
    const int count = static_cast<int>(pcb.copper_layer_names().size());
    if (profile.is_user_supplied() || !select_fab_profile_for_layers(count, profile.id).ok) {
        auto report = audit_board_fab_profile(pcb, profile);
        report.unverified_board_limits.emplace_back("copper_weight");
        return report;
    }
    // The native geometry pass has one set of copper limits. Do not silently
    // use the front layer for a stack with missing or incompatible rows.
    const auto* front = audit.find("F.Cu");
    const bool known = front && front->width.minimum_um && front->spacing.minimum_um &&
        !(count == 1 && front->copper_weight_oz == 2) &&
        std::all_of(audit.layers.begin(), audit.layers.end(), [&](const auto& row) {
            return row.width.minimum_um == front->width.minimum_um &&
                   row.spacing.minimum_um == front->spacing.minimum_um &&
                   row.width.recommended_um == front->width.recommended_um &&
                   row.spacing.recommended_um == front->spacing.recommended_um &&
                   (!outer(row.layer) || (row.pth_ring.minimum_um == front->pth_ring.minimum_um &&
                                         row.pth_ring.recommended_um == front->pth_ring.recommended_um));
        });
    if (known) {
        if (front->copper_weight_oz == 2) {
            if (audit.layers.size() == 2) {
                profile = lookup_fab_capability_profile("jlcpcb_2l_2oz").value();
            } else {
                profile.description = "JLCPCB standard multilayer, 2 oz copper";
                for (auto& s : profile.sources) {
                    if (s.limit == "min_track_width" || s.limit == "min_copper_spacing" ||
                        s.limit == "min_pth_annular_ring") {
                        s.conditions = "Multilayer, 2 oz copper, standard geometry outside BGA exceptions";
                        s.read_on = front->date;
                    }
                }
            }
        }
        profile.min_track_width_um = *front->width.minimum_um;
        profile.min_copper_spacing_um = *front->spacing.minimum_um;
        profile.min_pth_annular_ring_um = front->pth_ring.minimum_um.value_or(0);
    } else {
        profile.min_track_width_um = profile.min_copper_spacing_um = profile.min_pth_annular_ring_um = 0;
    }
    // Measure once at the larger distances. Restore the hard limits in the
    // report before classifying the measurements. Never raise a verdict for
    // a recommendation or compare an unconfirmed limit as a published one.
    profile.outer_copper_oz = 0;
    auto preferred = profile;
    if (known) {
        preferred.min_track_width_um = front->width.preferred_um();
        preferred.min_copper_spacing_um = front->spacing.preferred_um();
        preferred.min_pth_annular_ring_um = front->pth_ring.preferred_um();
    }
    const auto& holes = audit.holes;
    if (holes.pth_outer.minimum_um) preferred.pth_to_copper_outer_um = holes.pth_outer.preferred_um();
    if (holes.via_ring.minimum_um) preferred.min_via_annular_ring_um = holes.via_ring.preferred_um();
    auto report = audit_board_fab_profile(pcb, preferred);
    report.profile = std::move(profile);
    report.copper_assumed = std::any_of(audit.layers.begin(), audit.layers.end(),
                                         [](const auto& row) { return row.supplied || !row.copper_weight_oz; });
    if (!known) {
        report.unverified_board_limits.emplace_back("copper_weight");
    } else {
        report.profile.outer_copper_oz = static_cast<int>(*front->copper_weight_oz);
        if (!front->pth_ring.minimum_um && report.pth_holes_checked)
            report.unverified_board_limits.emplace_back("min_pth_annular_ring");
    }
    for (const auto& row : audit.layers) {
        if (row.mask_required && !row.mask_bridge.minimum_um)
            report.unverified_board_limits.push_back("mask_bridge." + row.layer);
    }
    constexpr auto kPthCopperCode = "below_recommended_pth_to_copper_outer";
    constexpr auto kViaRingCode = "below_recommended_via_annular_ring";
    constexpr auto kWidthCode = "below_recommended_track_width";
    constexpr auto kSpacingCode = "below_recommended_copper_spacing";
    constexpr auto kMaskCode = "below_recommended_mask_bridge";
    constexpr auto kPthRingCode = "below_recommended_pth_annular_ring";
    auto remove_from_failures = [&](FabLimitFinding& f, const FabThreshold& threshold, const char* code) {
        const auto level = threshold.evaluate(f.measured_um);
        // The mask geometry pass uses a tighter tolerance than the fabrication audit.
        if (level == FabMargin::Pass) return true;
        if (level != FabMargin::Warning) {
            if (threshold.minimum_um) f.limit_um = *threshold.minimum_um;
            return false;
        }
        f.category = "warning";
        f.code = code;
        f.message = "The measured value is below the recommended value";
        audit.warnings.push_back(f);
        return true;
    };
    std::erase_if(report.hard_limit_findings, [&](FabLimitFinding& f) {
        if (f.code == "pth_to_copper_outer") return remove_from_failures(f, holes.pth_outer, kPthCopperCode);
        if (f.code == "below_min_via_annular_ring") return remove_from_failures(f, holes.via_ring, kViaRingCode);
        if (!known) return false;
        if (f.code == "below_min_pth_annular_ring") return remove_from_failures(f, front->pth_ring, kPthRingCode);
        if (f.code == "below_min_track_width") return remove_from_failures(f, front->width, kWidthCode);
        if (f.code == "copper_spacing_violation" || f.code == "copper_touching")
            return remove_from_failures(f, front->spacing, kSpacingCode);
        return false;
    });
    for (auto f : audit.mask_findings) {
        const auto* row = audit.find(f.layer == "F.Mask" ? "F.Cu" : "B.Cu");
        if (row && !remove_from_failures(f, row->mask_bridge, kMaskCode))
            report.hard_limit_findings.push_back(std::move(f));
    }
    return report;
}

std::string format_fab_weight_mask_json(const FabWeightMaskAudit& audit,
                                       std::string (*quote)(std::string_view)) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const auto number = [&](const std::optional<double>& v) {
        if (v) out << *v;
        else out << "null";
    };
    out << "{\"layers\":[";
    for (const auto& r : audit.layers) {
        if (&r != &audit.layers.front()) out << ',';
        out << "{\"layer\":" << quote(r.layer) << ",\"copper_weight_oz\":";
        number(r.copper_weight_oz);
        out << ",\"copper_status\":" << quote(r.width.minimum_um && r.spacing.minimum_um ? "known" : "unknown")
            << ",\"mask_status\":" << quote(!outer(r.layer) ? "not_applicable" :
                                          r.mask_bridge.minimum_um ? "known" : "unknown")
            << ",\"supplied\":" << (r.supplied ? "true" : "false") << ",\"mask_color\":" << quote(r.mask_color)
            << ",\"source\":" << quote(r.source) << ",\"date\":" << quote(r.date) << ",\"width_um\":";
        number(r.width.minimum_um);
        out << ",\"spacing_um\":";
        number(r.spacing.minimum_um);
        out << ",\"pth_ring_um\":";
        number(r.pth_ring.minimum_um);
        out << ",\"recommended_pth_ring_um\":";
        number(r.pth_ring.recommended_um);
        out << ",\"mask_bridge_um\":";
        number(r.mask_bridge.minimum_um);
        out << ",\"recommended_width_um\":";
        number(r.width.recommended_um);
        out << ",\"recommended_spacing_um\":";
        number(r.spacing.recommended_um);
        out << ",\"recommended_mask_bridge_um\":";
        number(r.mask_bridge.recommended_um);
        out << '}';
    }
    out << "],\"recommended_pth_to_copper_outer_um\":";
    number(audit.holes.pth_outer.recommended_um);
    out << ",\"recommended_via_ring_um\":";
    number(audit.holes.via_ring.recommended_um);
    out << ",\"warnings\":[";
    for (const auto& f : audit.warnings) {
        if (&f != &audit.warnings.front()) out << ',';
        out << "{\"code\":" << quote(f.code) << ",\"subject\":" << quote(f.subject)
            << ",\"layer\":" << quote(f.layer) << ",\"other\":" << quote(f.other)
            << ",\"measured_um\":" << f.measured_um << ",\"recommended_um\":" << f.limit_um << '}';
    }
    out << "]}";
    return out.str();
}

}  // namespace kr
