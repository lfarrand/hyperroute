// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/nozzle_pickup_audit.hpp"

#include "kr/board_input.hpp"
#include "position_samples.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace kr {
namespace {

using Json = detail::JsonValue;

bool dimension(const Json& v) {
    return v.is_int && v.int_val >= -100'000'000 && v.int_val <= 100'000'000;
}

// Positive inside. Outside a corner, measure to the corner itself.
std::optional<double> inside_margin(Vec2 p, const Json& shape) {
    if (shape.obj_val.size() != 1) return {};
    const auto& [kind, data] = *shape.obj_val.begin();
    const auto& a = data.arr_val;
    if (!std::all_of(a.begin(), a.end(), dimension)) return {};
    if (kind == "circle" && a.size() == 3 && a[2].num_val > 0)
        return a[2].num_val - norm(p - Vec2{a[0].num_val, a[1].num_val});
    if (kind != "rect" || a.size() != 4 || a[0].num_val >= a[2].num_val ||
        a[1].num_val >= a[3].num_val) return {};
    const double x = std::min(p.x - a[0].num_val, a[2].num_val - p.x);
    const double y = std::min(p.y - a[1].num_val, a[3].num_val - p.y);
    if (x >= 0 && y >= 0) return std::min(x, y);
    return -norm({std::min(x, 0.0), std::min(y, 0.0)});
}

Vec2 package_point(Vec2 local, bool back) {
    // A flipped KiCad footprint has its local Y coordinates reversed.
    return {local.x, back ? -local.y : local.y};
}

void check_contact(NozzlePickupFinding& f, const detail::PositionSample& sample,
                   const KiCadFootprint& fp, const Json& profile) {
    const auto& fields = profile.obj_val;
    f.reason = "Invalid or incomplete pickup profile";
    if (fields.size() != 5 || !fields.contains("flat_um") || !fields.contains("excluded_um") ||
        !fields.contains("radius_um") || !fields.contains("tolerance_um") ||
        !fields.contains("machine_offset_um")) return;
    const auto& offset = fields.at("machine_offset_um").arr_val;
    const auto& radius = fields.at("radius_um");
    const auto& tolerance = fields.at("tolerance_um");
    const auto& excluded = fields.at("excluded_um");
    if (offset.size() != 2 || !dimension(offset[0]) || !dimension(offset[1]) ||
        !dimension(radius) || radius.num_val <= 0 || !dimension(tolerance) || tolerance.num_val < 0 ||
        excluded.kind != Json::Kind::Array) return;

    // The offset uses the CSV axes. The displacement already uses board
    // axes. Undo the board rotation before undoing the local side flip.
    const Vec2 shift{sample.negate_x ? -offset[0].num_val : offset[0].num_val, -offset[1].num_val};
    const Vec2 p = package_point(rotate(sample.displacement_um + shift, fp.rotation_deg), fp.layer == "B.Cu");
    const auto flat = inside_margin(p, fields.at("flat_um"));
    if (!flat) return;
    double clearance = *flat;
    std::string limit = "Flat area boundary";
    for (std::size_t i = 0; i < excluded.arr_val.size(); ++i) {
        const auto inside = inside_margin(p, excluded.arr_val[i]);
        if (!inside) return;
        if (-*inside < clearance) {
            clearance = -*inside;
            limit = "Excluded region " + std::to_string(i + 1);
        }
    }
    f.pickup_um = p;
    f.margin_um = clearance - (radius.num_val + tolerance.num_val);
    f.status = *f.margin_um < 0 ? "violated" : "verified";
    f.reason = limit;
}

}  // namespace

NozzlePickupReport audit_nozzle_pickup(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                      const PickAndPlaceOptions& positions, std::string_view profiles_json) {
    NozzlePickupReport report;
    detail::PositionSamples samples;
    const auto pos = detail::check_positions(pcb, assembly, positions, &samples);
    report.variant = assembly.variant;
    report.position_profile = pos.profile;
    report.csv_sha256 = pos.csv_sha256;
    report.profiles_sha256 = input_sha256(profiles_json);

    // An X or Y departure can be intentional. All other row errors prevent
    // us from assigning a unique position and orientation to this package.
    std::map<std::string, const PositionFinding*> errors;
    for (const auto& issue : pos.findings) {
        if (issue.issue == PositionIssue::X || issue.issue == PositionIssue::Y) continue;
        if (samples.contains(issue.reference)) errors.try_emplace(issue.reference, &issue);
        else if (issue.issue == PositionIssue::Unassessed) report.reason = issue.message;
    }
    if (samples.empty()) {
        if (report.reason.empty()) report.reason = "No fitted parts in the position selection";
        return report;
    }

    Json profiles;
    std::string error;
    const bool valid = detail::StrictJsonParser(profiles_json).parse(profiles, error) &&
                       profiles.kind == Json::Kind::Object;
    std::map<std::size_t, const KiCadFootprint*> footprints;
    for (const auto& fp : pcb.footprints) footprints.emplace(fp.top_level_index, &fp);
    if (report.reason.empty()) report.status = "verified";
    for (const auto& [ref, sample] : samples) {
        auto& f = report.findings.emplace_back();
        const auto& part = *sample.part;
        f.reference = ref;
        f.object_id = part.object_id;
        f.package = part.package;
        f.row = sample.row;
        const auto fp = footprints.find(part.top_level_index);
        if (const auto it = errors.find(ref); it != errors.end()) {
            f.row = it->second->row;
            f.reason = it->second->message;
        } else if (fp == footprints.end() || fp->second->layer != part.layer ||
                   !std::isfinite(fp->second->rotation_deg)) {
            f.reason = "Missing or inconsistent footprint";
        } else {
            const auto& pads = fp->second->pads;
            if (!pads.empty()) {
                Vec2 sum;
                for (const auto& pad : pads) sum = sum + pad.local_position_um;
                if (std::isfinite(sum.x) && std::isfinite(sum.y))
                    f.pad_center_um = package_point(sum * (1.0 / pads.size()), part.layer == "B.Cu");
            }
            if (!valid) f.reason = "Invalid pickup profile JSON";
            else if (!profiles.obj_val.contains(part.package)) f.reason = "Missing pickup profile";
            else check_contact(f, sample, *fp->second, profiles.obj_val.at(part.package));
        }
        if (f.status == "violated") report.status = "violated";
        else if (f.status == "unassessed" && report.status == "verified") report.status = "unassessed";
    }
    return report;
}

}  // namespace kr
