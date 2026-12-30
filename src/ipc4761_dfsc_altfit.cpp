// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ipc4761_dfsc_altfit.hpp"

#include <stdexcept>

namespace kr::dfsc {
namespace {

void require(bool valid) {
    if (!valid) throw std::invalid_argument("invalid DFSC input or unrecognized profile");
}

bool positive(double n) { return std::isfinite(n) && n > 0; }

void check(Assessment& result, bool ok, const char* reason) {
    if (!ok) {
        result.status = AssessmentStatus::Fail;
        result.reasons.emplace_back(reason);
    }
}

void validate(const Profile& p) {
    require(std::find(profiles().begin(), profiles().end(), p) != profiles().end());
}

}  // namespace

Assessment assess_via(const ViaSite& via, ViaLimits limits) {
    using T = ViaProtectionType;
    static constexpr std::array types{T::I, T::II, T::III, T::IV, T::V, T::VI, T::VII};
    const auto type = types.at(static_cast<size_t>(via.required));
    require(positive(limits.min_overlap_um) && limits.max_encroachment_um >= 0 &&
            std::isfinite(limits.max_encroachment_um) && limits.max_deviation_um >= 0 &&
            std::isfinite(limits.max_deviation_um));
    Assessment result{via.id, AssessmentStatus::Pass, {}};
    check(result, via_protection_type(via.resolved) == type, "protection");
    if (type == T::I || type == T::II || type == T::IV || type == T::VI)
        check(result, std::isfinite(via.mask_overlap_um) && via.mask_overlap_um >= limits.min_overlap_um,
              "mask coverage");
    check(result, via.pad_encroachment_um >= 0 && via.pad_encroachment_um <= limits.max_encroachment_um,
          "mask encroachment");
    if (type != T::I && type != T::II)
        check(result, std::abs(via.surface_deviation_um) <= limits.max_deviation_um, "planarity");
    check(result, !via.in_pad || type == T::VII, "via in pad requires filled cap");
    check(result, !via.paste_over_hole || (via.in_pad && type == T::VII), "paste over exposed via");
    return result;
}

const std::array<Profile, 9>& profiles() {
    constexpr auto source = "HyperRoute DFSC engineering screen";
    static const std::array<Profile, 9> rows{{
        {1, 'A', 1, source, {150, 200, 200, 250, 350, 250, 75}},
        {1, 'B', 1, source, {125, 150, 150, 200, 300, 200, 50}},
        {1, 'C', 1, source, {100, 100, 100, 150, 250, 150, 25}},
        {2, 'A', 1, source, {175, 225, 225, 275, 375, 275, 100}},
        {2, 'B', 1, source, {150, 175, 175, 225, 325, 225, 75}},
        {2, 'C', 1, source, {125, 125, 125, 175, 275, 175, 50}},
        {3, 'A', 1, source, {200, 250, 250, 300, 400, 300, 125}},
        {3, 'B', 1, source, {175, 200, 200, 250, 350, 250, 100}},
        {3, 'C', 1, source, {150, 150, 150, 200, 300, 200, 75}},
    }};
    return rows;
}

Assessment assess_dimensions(const Profile& profile, std::string id, Dimensions actual) {
    validate(profile);
    const auto& m = profile.minimum;
    Assessment result{id, AssessmentStatus::Pass, {}};
    check(result, actual.ring >= m.ring, "annular ring");
    check(result, actual.trace >= m.trace, "trace");
    check(result, actual.space >= m.space, "space");
    check(result, actual.hole_to_copper >= m.hole_to_copper, "hole to copper");
    check(result, actual.toe >= m.toe, "toe");
    check(result, actual.heel >= m.heel, "heel");
    check(result, actual.side >= m.side, "side");
    return result;
}

std::vector<Sliver> slivers(const std::vector<PlaneVoid>& voids, double min_web_um) {
    require(positive(min_web_um));
    std::vector<Sliver> result;
    for (size_t i = 0; i < voids.size(); ++i) {
        const auto& a = voids[i];
        const auto box = a.outline.bbox();
        require(!a.layer.empty() && positive(box.x1 - box.x0) && positive(box.y1 - box.y0));
        for (size_t j = 0; j < i; ++j) {
            const auto& b = voids[j];
            if (a.layer != b.layer) continue;
            const double web = dist_shape_shape(a.outline, b.outline);
            if (web > kZeroGap && web < min_web_um) result.push_back({a.layer, b.id, a.id, web});
        }
    }
    return result;
}

Assessment assess_insertion(std::string id, Insertion pin, InsertionLimits limits) {
    require(positive(pin.thickness_um) && positive(pin.finished_hole_um) && positive(pin.diameter_um) &&
            positive(pin.lead_um) && pin.standoff_um >= 0 && std::isfinite(pin.standoff_um) &&
            limits.min_protrusion_um >= 0 && limits.min_protrusion_um <= limits.max_protrusion_um &&
            std::isfinite(limits.max_protrusion_um) && limits.min_ratio >= 0 &&
            limits.min_ratio <= limits.max_ratio && limits.max_ratio <= 1);
    Assessment result{id, AssessmentStatus::Pass, {}};
    const double protrusion = pin.lead_um - pin.standoff_um - pin.thickness_um;
    const double ratio = pin.diameter_um / pin.finished_hole_um;
    check(result, protrusion >= limits.min_protrusion_um, "insufficient insertion");
    check(result, protrusion <= limits.max_protrusion_um, "excess protrusion");
    check(result, ratio >= limits.min_ratio && ratio <= limits.max_ratio, "lead to hole ratio");
    return result;
}

std::vector<Assessment> assess_alternates(const Profile& p, Lands pads, const std::vector<Alternate>& approved) {
    validate(p);
    require(positive(pads.width_um) && positive(pads.length_um) && positive(pads.pitch_um) &&
            (!pads.hole_um || positive(*pads.hole_um)));
    auto valid = [](const std::optional<Range>& r) {
        return r && positive(r->min) && positive(r->max) && r->min <= r->max;
    };
    std::vector<Assessment> results;
    for (const auto& a : approved) {
        Assessment fit{a.mpn, AssessmentStatus::Pass, {}};
        if (a.mpn.empty() || !valid(a.width) || !valid(a.span) || !valid(a.length) ||
            (pads.hole_um && !valid(a.pin_diameter))) {
            fit.status = AssessmentStatus::Unassessed;
            fit.reasons.emplace_back("missing or invalid supplier dimensions");
        } else {
            // Independent tolerances. Longest lead and smallest span consume the most heel.
            const double toe = (pads.pitch_um + pads.length_um - a.span->max) / 2;
            const double heel = (a.span->min - pads.pitch_um + pads.length_um) / 2 - a.length->max;
            check(fit, toe >= p.minimum.toe, "toe");
            check(fit, heel >= p.minimum.heel, "heel");
            check(fit, (pads.width_um - a.width->max) / 2 >= p.minimum.side, "side");
            if (pads.hole_um) {
                const double bore = *pads.hole_um;
                check(fit, a.pin_diameter->max < bore, "pin diameter");
                check(fit, (std::min(pads.width_um, pads.length_um) - bore) / 2 >= p.minimum.ring,
                      "annular ring");
            }
        }
        results.push_back(fit);
    }
    return results;
}

}  // namespace kr::dfsc
