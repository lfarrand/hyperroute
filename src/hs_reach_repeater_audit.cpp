// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hs_reach_repeater_audit.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace kr {
namespace {

HsReachReport refuse(std::string reason) {
    HsReachReport report;
    report.refusal = std::move(reason);
    return report;
}

bool endpoint(const KiCadPad& pad, const std::string& pin) {
    for (char separator : {'-', '.', ':'})
        if (pin == pad.footprint_ref + separator + pad.pad_number) return true;
    return false;
}

bool matches(const ChannelPart& model, const XSignalSeriesBreakdown& part) {
    if (part.ref.empty()) return false;
    if (const auto* active = std::get_if<Repeater>(&model))
        return active->series_ref == part.ref &&
               ((active->type == Repeater::Type::Retimer && part.kind == "retimer") ||
                (active->type == Repeater::Type::Redriver && part.kind == "redriver"));
    if (const auto* choke = std::get_if<DifferentialChoke>(&model))
        return choke->series_ref == part.ref && part.kind == "common_mode_choke";
    const auto* passive = std::get_if<LossSpan>(&model);
    return passive && passive->series_ref == part.ref && !passive->via && passive->length_mm == 0 &&
           (part.kind == "resistor" || part.kind == "capacitor" || part.kind == "inductor" ||
            part.kind == "ferrite_bead" || part.kind == "series_passive");
}

// The channel audit checks the absolute S_cd21 limit. Check the ratio too.
// In dB the difference is linear between samples. Its maximum occurs at
// a sample or at a band edge. The channel audit has checked the table.
bool excess_conversion(const DifferentialChoke& choke, double low, double high) {
    const auto ratio = [](const MixedModePoint& p) { return p.scd21_db - p.sdd21_db; };
    for (std::size_t i = 1; i < choke.samples.size(); ++i) {
        const auto& a = choke.samples[i - 1];
        const auto& b = choke.samples[i];
        if (b.mhz < low || a.mhz > high) continue;
        for (double f : {std::max(low, a.mhz), std::min(high, b.mhz)}) {
            const double t = (f - a.mhz) / (b.mhz - a.mhz);
            if (std::lerp(ratio(a), ratio(b), t) > choke.max_conversion_db) return true;
        }
    }
    return false;
}

} // namespace

HsReachReport audit_hs_reach(const KiCadPcb& pcb, const XSignalSpec& path, const HsReachRules& rules) {
    if (!rules.cable || rules.cable->via || !rules.cable->series_ref.empty())
        return refuse("Supply a cable model for the far end.");
    XSignalAuditOptions options;
    options.read_board_properties = false;
    const auto audit = audit_xsignals(pcb, {path}, {}, options);
    const auto& signal = audit.xsignals.front();
    if (!signal.connected || signal.ambiguous_branch || signal.polarity_swapped ||
        signal.net_names.size() != signal.series_components.size() + 1)
        return refuse("The xSignal has no unique path.");
    if (rules.series.size() != signal.series_components.size())
        return refuse("Supply one model for each series part.");

    ReachModel model{rules.usb4, rules.rate_mbps, rules.launch_jitter_ps,
                     rules.port, rules.far_end, *rules.cable, {}};
    HsReachReport report;
    std::set<std::string> series_pins;
    std::string source = signal.start_pin;
    // xSignal groups copper by net and layer. Only the net list gives
    // the path order. Charge all copper on a net before its receiver.
    for (std::size_t i = 0; i < signal.net_names.size(); ++i) {
        const auto& net = signal.net_names[i];
        for (const auto& trace : signal.net_segments) {
            if (trace.net_name != net) continue;
            const auto layer = rules.layers.find(trace.layer);
            if (layer == rules.layers.end()) return refuse("Supply loss data for " + trace.layer);
            const auto& loss = layer->second;
            model.ordered_parts.emplace_back(LossSpan{trace.length_mm, loss.db_per_in, 0,
                                                       trace.length_mm * loss.jitter_ps_per_mm});
        }
        for (const auto& via : signal.vias)
            if (via.net_name == net)
                model.ordered_parts.emplace_back(LossSpan{via.barrel_length_mm, 0, rules.via_loss_db,
                                                           rules.via_jitter_ps, true});
        if (i == rules.series.size()) break;
        const auto& part = signal.series_components[i];
        const auto& device = rules.series[i];
        if (part.in_net != net || part.out_net != signal.net_names[i + 1] || !matches(device, part))
            return refuse("Check the series model for " + part.ref);
        series_pins.insert(part.ref + "-" + part.in_pin);
        series_pins.insert(part.ref + "-" + part.out_pin);
        model.ordered_parts.push_back(device);
        if (const auto* active = std::get_if<Repeater>(&device)) {
            report.locations.push_back({source, part.ref});
            if (active->type == Repeater::Type::Retimer) source = part.ref;
        }
    }
    report.locations.push_back({source, signal.end_pin});
    report.locations.push_back({source, "far_end"});

    // A shunt does not appear in the series list. Require a model for
    // each extra data pin, even if its reference does not start with D.
    std::set<std::string> fitted_pins;
    std::set<std::string> attached;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (std::ranges::find(signal.net_names, pad.net_name) == signal.net_names.end()) continue;
            const auto pin = fp.reference + "-" + pad.pad_number;
            if (!fp.dnp && !fitted_pins.insert(pin).second) return refuse("Duplicate data pin " + pin);
            if (series_pins.contains(pin) || endpoint(pad, signal.start_pin) || endpoint(pad, signal.end_pin)) {
                if (fp.dnp) return refuse("The path uses an unfitted part at " + pin);
                continue;
            }
            if (!fp.dnp) attached.insert(pin);
        }
    }
    for (const auto& pin : attached) {
        const auto clamp = rules.data_clamps.find(pin);
        if (clamp == rules.data_clamps.end() || clamp->second.cj_v_pf.empty())
            return refuse("Supply junction capacitance for " + pin);
        report.data_pins.push_back(pin);
        model.ordered_parts.emplace_back(clamp->second);
    }
    if (attached.size() != rules.data_clamps.size()) return refuse("Check the data clamp pins.");
    for (const auto& [ref, rail] : rules.rail_clamps) {
        if (ref.empty()) return refuse("Supply the rail clamp reference.");
        model.ordered_parts.emplace_back(rail);
    }

    report.channel = audit_reach(signal, model);
    if (report.channel.status == "unassessed") return refuse("Check the channel limits and device data.");
    for (const auto& device : rules.series) {
        const auto* choke = std::get_if<DifferentialChoke>(&device);
        if (choke && excess_conversion(*choke, rules.rate_mbps / 2, report.channel.third_mhz) &&
            std::ranges::find(report.channel.issues, "si.cmc_mode_conversion") == report.channel.issues.end()) {
            report.channel.issues.emplace_back("si.cmc_mode_conversion");
            report.channel.status = "fail";
        }
    }
    return report;
}

} // namespace kr
