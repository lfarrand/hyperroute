// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fuse_copper_footprint_audit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string_view>
#include <utility>

namespace kr::reliability_preflight {
namespace {

constexpr auto kCopperCode = "preflight.fuse-copper-damage";
constexpr auto kElectricalCode = "preflight.pad-conflict";
constexpr auto kProcessCode = "preflight.footprint-process-limit";
constexpr auto kUnknownCode = "preflight.unassessed";

bool stated(std::string_view text) {
    return text.find_first_not_of(" \t\r\n\f\v") != std::string_view::npos;
}

bool valid(Band b) {
    return std::isfinite(b.low) && std::isfinite(b.high) && b.low <= b.high;
}

bool covers(const std::vector<double>& edges, Band range) {
    if (edges.size() < 2 || !valid(range) || !std::isfinite(edges.front())
        || range.low < edges.front() || range.high > edges.back()) return false;
    for (std::size_t i = 1; i < edges.size(); ++i)
        if (!std::isfinite(edges[i]) || edges[i] <= edges[i - 1]) return false;
    return true;
}

std::optional<Band> envelope(const I2tCurve& curve, const FaultPath& path) {
    const auto& amps = curve.current_edges_a;
    const auto& temps = curve.ambient_edges_c;
    if (!stated(curve.source) || !covers(amps, path.current_a) || !covers(temps, path.ambient_c)
        || amps.front() < 0 || path.current_a.low <= 0 || temps.front() < -273.15) return {};
    const auto columns = amps.size() - 1;
    const auto count = curve.cells_a2s.size();
    if (count % columns != 0 || count / columns != temps.size() - 1) return {};

    Band result{std::numeric_limits<double>::max(), 0};
    for (std::size_t t = 0; t + 1 < temps.size(); ++t) {
        if (temps[t] > path.ambient_c.high || temps[t + 1] < path.ambient_c.low) continue;
        for (std::size_t a = 0; a < columns; ++a) {
            if (amps[a] > path.current_a.high || amps[a + 1] < path.current_a.low) continue;
            const auto cell = curve.cells_a2s[t * columns + a];
            if (!valid(cell) || cell.low <= 0) return {};
            result.low = std::min(result.low, cell.low);
            result.high = std::max(result.high, cell.high);
        }
    }
    return result;
}

void measure(Finding& row, const std::string& name, Band band) {
    row.measurements[name + "_low"] = band.low;
    row.measurements[name + "_high"] = band.high;
}

void withhold(Finding& row, const char* reason) {
    row.verdict = Verdict::Unassessed;
    row.reason = reason;
    row.details["code"] = kUnknownCode;
}

const char* feature_name(CopperKind kind) {
    switch (kind) {
    case CopperKind::unknown: return "";
    case CopperKind::trace: return "trace";
    case CopperKind::via_barrel: return "via_barrel";
    case CopperKind::pad_escape_neck: return "pad_escape_neck";
    }
    return "";
}

}  // namespace

FaultResult audit_fuse_path(const FaultPath& path) {
    FaultResult result;
    auto& rows = result.report.findings;
    Finding summary{"fuse clearing", path.fuse, Verdict::Unassessed, {}, {}, {}};
    summary.details = {{"curve", path.clearing.source}, {"order", "indeterminate"}};
    if (valid(path.current_a)) measure(summary, "current_a", path.current_a);
    if (valid(path.ambient_c)) measure(summary, "ambient_c", path.ambient_c);
    const auto clearing = envelope(path.clearing, path);
    if (!clearing || !stated(path.fuse) || path.copper.empty()) {
        withhold(summary, path.copper.empty() ? "The fault path has no copper data."
                                            : "Check the fuse data and the curve range.");
        rows.push_back(std::move(summary));
        return result;
    }
    measure(summary, "clearing_a2s", *clearing);

    // Check the entire path before we give an order. Keep the first tie in path order.
    std::set<std::string> ids;
    std::optional<std::size_t> unknown;
    std::size_t weakest = 0;
    Band minimum;
    for (const auto& feature : path.copper) {
        Finding row{"copper damage", feature.id, Verdict::Unassessed, {}, {}, {}};
        row.details = {{"feature", feature_name(feature.kind)}, {"curve", feature.damage.source}};
        const auto damage = envelope(feature.damage, path);
        if (!damage || !stated(feature.id) || !ids.insert(feature.id).second
            || row.details.at("feature").empty()) {
            withhold(row, "Check the copper identity, damage data and curve range.");
        } else {
            measure(row, "damage_a2s", *damage);
            if (!valid(minimum) || damage->low < minimum.low) {
                minimum = *damage;
                weakest = rows.size();
            }
            if (clearing->high < damage->low) {
                row.verdict = Verdict::Pass;
            } else if (damage->high < clearing->low) {
                row.verdict = Verdict::Fail;
                row.reason = "Copper damage occurs before the fuse clears.";
                row.details["code"] = kCopperCode;
            } else {
                withhold(row, "The clearing and damage bands overlap.");
            }
        }
        if (row.verdict == Verdict::Unassessed && !unknown) unknown = rows.size();
        rows.push_back(std::move(row));
    }
    const auto& limit = rows[unknown.value_or(weakest)];
    summary.details["limiting_feature"] = limit.subject;
    summary.details["damage_curve"] = limit.details.at("curve");
    summary.measurements.insert(limit.measurements.begin(), limit.measurements.end());
    if (unknown) {
        // Keep the measurements. Do not let a local result set the report order.
        for (auto& row : rows)
            if (row.verdict != Verdict::Unassessed)
                withhold(row, "The full path has an unresolved feature.");
        withhold(summary, "The data do not establish an order for the full path.");
    } else {
        summary.verdict = limit.verdict;
        if (limit.verdict == Verdict::Fail) {
            result.order = Ordering::copper_fails_first;
            summary.details["order"] = "copper_fails_first";
            summary.reason = limit.reason;
            summary.details["code"] = kCopperCode;
        } else {
            result.order = Ordering::fuse_clears_first;
            summary.details["order"] = "fuse_clears_first";
        }
    }
    rows.insert(rows.begin(), std::move(summary));
    return result;
}

namespace {

void check(Finding& row, bool pass, const char* reason, const char* code = kProcessCode) {
    row.verdict = pass ? Verdict::Pass : Verdict::Fail;
    if (!pass) {
        row.reason = reason;
        row.details["code"] = code;
    }
}

void check_function(Finding& row, const PackagePad& pad) {
    row.details["source"] = pad.function_source;
    if (pad.board_net) row.details["board_net"] = *pad.board_net;
    const bool connect = pad.function == PadFunction::connect;
    if ((!connect && pad.function != PadFunction::isolate) || !stated(pad.function_source)
        || (connect ? !stated(pad.required_net) : !pad.required_net.empty())
        || !pad.board_net || (!pad.board_net->empty() && !stated(*pad.board_net))) {
        withhold(row, "Supply the pad function and the board net.");
        return;
    }
    row.details["function"] = connect ? "connect" : "isolate";
    row.details["required_net"] = pad.required_net;
    check(row, pad.required_net == *pad.board_net, "The pad net conflicts with its function.", kElectricalCode);
}

void check_paste(Finding& row, const PackagePad& pad, const FootprintProcess& process) {
    const auto area = pad.aperture_area_mm2;
    const auto limits = process.paste_percent;
    if (!stated(process.source) || !valid(limits) || limits.low < 0 || limits.high > 100
        || !valid(area) || area.low < 0 || !std::isfinite(pad.pad_area_mm2) || pad.pad_area_mm2 <= 0) {
        withhold(row, "Supply the paste limits and the pad and aperture areas.");
        return;
    }
    const Band coverage{area.low / pad.pad_area_mm2 * 100, area.high / pad.pad_area_mm2 * 100};
    if (!valid(coverage)) {
        withhold(row, "Check the area ratio.");
        return;
    }
    row.measurements["pad_area_mm2"] = pad.pad_area_mm2;
    measure(row, "aperture_area_mm2", area);
    measure(row, "paste_percent", coverage);
    measure(row, "allowed_percent", limits);
    check(row, coverage.low >= limits.low && coverage.high <= limits.high,
          "The paste coverage can go outside the process limits.");
}

void check_via(Finding& row, const PadVia& via, const FootprintProcess& process) {
    row.details["via_specification"] = via.process_source;
    const auto& v = via.protection;
    const auto state = [](ViaFeature value) {
        if (value == ViaFeature::Yes) return "yes";
        if (value == ViaFeature::No) return "no";
        return "unspecified";
    };
    row.details["filled"] = state(v.filled);
    row.details["capped"] = state(v.capped);
    row.details["tent_front"] = state(v.tent_front);
    row.details["tent_back"] = state(v.tent_back);
    if (v.filled == ViaFeature::No || v.capped == ViaFeature::No) {
        check(row, false, "Solder can enter the via. Specify fill and cap.");
    } else if (v.filled == ViaFeature::Yes && v.capped == ViaFeature::Yes
               && stated(via.process_source) && stated(process.source)) {
        row.verdict = Verdict::Pass;
        row.details["process"] = "VIPPO";
    } else {
        withhold(row, "Confirm the via fill and cap on the fabrication order.");
    }
}

void check_escape(Finding& row, Band gap, const FootprintProcess& process) {
    const double required = process.trace_width_um + 2 * process.clearance_um;
    if (!stated(process.source) || !valid(gap) || !std::isfinite(required)
        || process.trace_width_um <= 0 || process.clearance_um <= 0) {
        withhold(row, "Supply the copper gap, trace width and clearance.");
        return;
    }
    measure(row, "copper_gap_um", gap);
    row.measurements["trace_width_um"] = process.trace_width_um;
    row.measurements["clearance_um"] = process.clearance_um;
    row.measurements["required_um"] = required;
    check(row, gap.low >= required, "The trace and both clearances do not fit.");
}

void check_mask(Finding& row, Band gap, const FootprintProcess& process, const std::string& color) {
    row.details["mask_color"] = color;
    const auto it = process.mask_by_color.find(color);
    if (!stated(process.source) || !stated(color) || it == process.mask_by_color.end()
        || !valid(gap) || !it->second.registration_um) {
        withhold(row, "Supply the mask gap and the process rule for this color.");
        return;
    }
    const auto& rule = it->second;
    const double edge = *rule.registration_um;
    const Band dam{gap.low - 2 * edge, gap.high + 2 * edge};
    if (!valid(dam) || edge < 0 || !std::isfinite(rule.minimum_dam_um) || rule.minimum_dam_um <= 0) {
        withhold(row, "Check the mask registration tolerance and the minimum dam width.");
        return;
    }
    measure(row, "mask_gap_um", gap);
    measure(row, "dam_um", dam);
    row.measurements["registration_um"] = edge;
    row.measurements["minimum_dam_um"] = rule.minimum_dam_um;
    check(row, dam.low >= rule.minimum_dam_um, "The mask dam can be too narrow after registration.");
}

}  // namespace

Report audit_package_pad(const PackagePad& pad, const FootprintProcess& process,
                         const std::string& mask_color) {
    Report report;
    auto& rows = report.findings;
    const auto add = [&](const char* rule, const char* domain = "assembly") -> Finding& {
        return rows.emplace_back(Finding{rule, pad.pin, Verdict::Unassessed, {}, {},
            {{"domain", domain}, {"package", pad.package}, {"source", process.source}}});
    };
    if (!stated(pad.pin) || !stated(pad.package)) {
        withhold(add("pad identity"), "Supply the package and pin.");
        return report;
    }
    if (pad.function != PadFunction::not_exposed)
        check_function(add("exposed pad", "electrical"), pad);
    const auto assembly_start = rows.size();
    check_paste(add("paste coverage"), pad, process);
    if (!pad.vias) {
        withhold(add("via wicking"), "Supply the list of vias in the pad.");
    } else {
        std::set<std::string> ids;
        for (const auto& via : *pad.vias) {
            auto& row = add("via wicking");
            row.details["via"] = via.id;
            if (!stated(via.id) || !ids.insert(via.id).second)
                withhold(row, "Supply a unique via ID.");
            else
                check_via(row, via, process);
        }
    }
    check_escape(add("pad escape"), pad.copper_gap_um, process);
    check_mask(add("mask dam"), pad.mask_opening_gap_um, process, mask_color);
    for (std::size_t i = assembly_start; i < rows.size(); ++i) {
        if (rows[i].verdict != Verdict::Pass) {
            rows[i].details["first_assembly_limit"] = "true";
            break;
        }
    }
    return report;
}

}  // namespace kr::reliability_preflight
