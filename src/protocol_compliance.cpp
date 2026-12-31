// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/protocol_compliance.hpp"

#include "kr/hs_channel_reach_cphy.hpp"
#include "kr/xsignal.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <iterator>
#include <set>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace kr {
namespace {

using Number = std::optional<double>;

bool present(const std::string& text) {
    return text.find_first_not_of(" \r\n\t") != std::string::npos;
}

bool cited(const ProtocolSource& source) {
    return present(source.revision) && present(source.table);
}

bool known(Number value) { return value && std::isfinite(*value); }
bool nonnegative(Number value) { return known(value) && *value >= 0; }
bool positive(Number value) { return known(value) && *value > 0; }

void combine(std::string& status, const std::string& next) {
    if (next == "fail" || (next == "unassessed" && status != "fail")) status = next;
}

ProtocolCheck check(const std::string& signal, std::string constraint, std::string unit,
                    const ProtocolSource& source, Number actual, Number limit, bool minimum) {
    ProtocolCheck result{{}, {}, signal, std::move(constraint), std::move(unit), source,
                         actual, limit, {}, "unassessed", {}};
    result.comparison = minimum ? "minimum" : "maximum";
    if (!cited(source)) result.reason = "missing revision or table";
    else if (!known(limit)) result.reason = "missing or invalid limit";
    else if (!known(actual)) result.reason = "missing or invalid measurement";
    else {
        const double margin = minimum ? *actual - *limit : *limit - *actual;
        if (std::isfinite(margin)) {
            result.margin = margin;
            result.status = margin >= 0 ? "pass" : "fail";
        } else result.reason = "nonfinite margin";
    }
    return result;
}

// Table PC1 in the architecture document. Board design allocations only.
// Frequencies are per lane. C-PHY uses worst pairwise results within a trio.
struct Allocation {
    const char* protocol;
    const char* standard;
    double ghz, insertion, reflection, skew, impedance, tolerance, stub, coupling;
    Number com;
};

constexpr Allocation allocations[] = {
    {"PCIe Gen3", "PCI Express Base 3.0", 4, 20, 10, 5, 85, 8.5, 0.5, -30, {}},
    {"PCIe Gen4", "PCI Express Base 4.0", 8, 28, 10, 3, 85, 8.5, 0.3, -32, {}},
    {"PCIe Gen5", "PCI Express Base 5.0", 16, 36, 10, 2, 85, 8.5, 0.2, -35, {}},
    {"PCIe Gen6", "PCI Express Base 6.0", 16, 32, 12, 1, 85, 8.5, 0.15, -38, {}},
    {"10GBASE-KR", "IEEE 802.3-2022 Cl. 72", 5.15625, 24, 10, 5, 100, 10, 0.5, -30, {}},
    {"25GBASE-KR", "IEEE 802.3-2022 Cl. 111", 12.890625, 30, 10, 2, 100, 10, 0.25, -35, 3},
    {"100GBASE-KR4", "IEEE 802.3-2022 Cl. 93", 12.890625, 30, 10, 2, 100, 10, 0.25, -35, 3},
    {"USB4 Gen3", "USB4 2.0 (November 2025)", 10, 7.5, 0, 3, 85, 8.5, 0.3, -32, {}},
    {"DisplayPort UHBR20", "DisplayPort 2.1", 10, 18, 10, 3, 100, 10, 0.3, -32, {}},
    {"MIPI D-PHY", "D-PHY 2.1", 2.25, 6, 12, 5, 100, 10, 0.5, -30, {}},
    {"MIPI C-PHY", "C-PHY 2.0", 2.25, 6, 12, CphyTrio::max_skew_ps,
     CphyTrio::target_ohm, CphyTrio::tolerance_ohm, 0.5, -30, {}},
};

constexpr const char* memory_names[] = {"DDR4", "DDR5", "LPDDR5"};
constexpr const char* memory_revisions[] = {"JESD79-4D", "JESD79-5B", "JESD209-5B"};

// USB4 2.0 (November 2025), Table 3-9, section 3.1.4.1.1. Convert
// signed SDD11 at TP3' to minimum positive return loss. Keep sub-picodB
// variations between math libraries out of the serialized mask.
Number usb4_return_floor(double ghz) {
    if (!(ghz > 0.05 && ghz <= 12)) return {};
    if (ghz <= 3) return 8.5;
    return std::round((3.5 - 8.3 * std::log10(ghz / 12)) * 1e12) / 1e12;
}

void channel_checks(const ChannelMask& mask, const ChannelMeasurement& channel,
                    bool require_com, ProtocolComplianceReport& report) {
    auto add = [&](std::string metric, const char* unit, Number value, Number limit, bool minimum = false,
                   const ProtocolSource* source = nullptr) {
        auto row = check(channel.name, std::move(metric), unit, source ? *source : mask.source,
                         value, limit, minimum);
        combine(report.status, row.status);
        report.channel_checks.push_back(std::move(row));
    };
    const auto magnitude = [](Number x) -> Number { return known(x) ? Number(std::abs(*x)) : Number{}; };
    const auto valid = [](Number x) -> Number { return nonnegative(x) ? x : Number{}; };
    if (report.protocol == "MIPI C-PHY") {
        const auto trio = channel.trio ? extract_trio(*channel.trio) : TrioReport{};
        if (trio.status == "unassessed" || mask.impedance_ohm != CphyTrio::target_ohm) {
            report.issues.push_back(channel.name + " needs a coupled trio and a 100 ohm target");
            return;
        }
        // A kit can tighten the board limits. It cannot waive them.
        const auto& model = *channel.trio;
        const double worst = *trio.channel.impedance_ohm;
        const auto cap = [&](Number limit, double ceiling) -> Number {
            return valid(limit) ? Number(std::min(*limit, ceiling)) : Number{};
        };
        const auto tolerance = cap(mask.tolerance_ohm, model.tolerance_ohm);
        add("intra_trio_skew", "ps", trio.channel.signed_skew_ps, cap(mask.skew_ps, model.max_skew_ps));
        add("impedance_deviation", "ohm", std::abs(worst - model.target_ohm), tolerance);
        const bool lower = worst < model.target_ohm;
        add("worst_pair_impedance", "ohm", worst,
            tolerance ? Number(model.target_ohm + (lower ? -*tolerance : *tolerance)) : Number{}, lower);
        add("intra_trio_gap", "W", model.intra_gap_w, model.min_intra_gap_w, true);
        add("inter_trio_gap", "W", model.inter_gap_w, model.min_inter_gap_w, true);
        add("continuous_return", "bool", *model.continuous_return ? 1 : 0, 1, true);
        combine(report.status, trio.status);
        report.issues.insert(report.issues.end(), trio.issues.begin(), trio.issues.end());
    } else if (channel.trio) {
        report.issues.push_back(channel.name + " has incompatible trio evidence");
        return;
    } else {
        add("intra_pair_skew", "ps", magnitude(channel.signed_skew_ps), valid(mask.skew_ps));
        Number deviation;
        if (positive(channel.impedance_ohm) && positive(mask.impedance_ohm))
            deviation = std::abs(*channel.impedance_ohm - *mask.impedance_ohm);
        add("impedance_deviation", "ohm", deviation, valid(mask.tolerance_ohm));
    }
    add("via_stub", "mm", valid(channel.stub_mm), valid(mask.stub_mm));
    add("crosstalk", "dB", channel.crosstalk_db, mask.crosstalk_db);
    if (require_com || mask.min_com_db) add("COM", "dB", channel.com_db, mask.min_com_db, true);

    // Require a measurement at every knot. Also check every measured interior
    // frequency so a resonance cannot hide between two passing endpoints.
    std::map<double, ChannelPoint> samples;
    bool ordered = mask.knots.size() >= 2;
    double previous = 0;
    for (const auto& point : mask.knots) {
        ordered = ordered && positive(point.ghz) && point.ghz > previous;
        previous = point.ghz;
    }
    for (const auto& point : channel.samples) {
        if (!positive(point.ghz) || !samples.emplace(point.ghz, point).second) ordered = false;
    }
    if (!ordered) {
        add("frequency_grid", "GHz", {}, {});
        return;
    }
    for (const auto& knot : mask.knots) samples.try_emplace(knot.ghz, ChannelPoint{knot.ghz, {}, {}});
    const bool usb_rx = mask.return_model == "usb4_gen3_tp3_prime" && report.protocol == "USB4 Gen3";
    auto upper = mask.knots.begin();
    for (const auto& [freq, sample] : samples) {
        const bool in_band = freq >= mask.knots.front().ghz && freq <= mask.knots.back().ghz;
        const auto usb_limit = usb_rx ? usb4_return_floor(freq) : Number{};
        if (usb_rx && (in_band || usb_limit)) {
            const auto measured = channel.return_plane == "TP3'" ? valid(sample.return_db) : Number{};
            add("return_loss", "dB", measured, usb_limit, true, &mask.return_source);
            report.channel_checks.back().ghz = freq;
        }
        if (!in_band) continue;
        while (upper->ghz < freq) ++upper;
        auto bound = [&](Number ChannelPoint::*field) -> Number {
            const auto right = valid((*upper).*field);
            if (upper->ghz == freq) return right;
            const auto& lower = *std::prev(upper);
            const auto left = valid(lower.*field);
            if (!left || !right) return {};
            return std::lerp(*left, *right, (freq - lower.ghz) / (upper->ghz - lower.ghz));
        };
        add("insertion_loss", "dB", valid(sample.insertion_db), bound(&ChannelPoint::insertion_db));
        report.channel_checks.back().ghz = freq;
        if (!usb_rx) {
            const auto floor = mask.return_model == "linear" ? bound(&ChannelPoint::return_db) : Number{};
            add("return_loss", "dB", valid(sample.return_db), floor, true);
            report.channel_checks.back().ghz = freq;
        }
    }
}

Number delay(const ProtocolPath& path) {
    if (!present(path.name) || !nonnegative(path.pcb_ps) || !nonnegative(path.package_ps) ||
        !nonnegative(path.via_ps)) return {};
    return *path.pcb_ps + *path.package_ps + *path.via_ps;
}

Number sample_time(const ProtocolCapture& capture) {
    const auto flight = delay(capture.reference);
    if (!known(flight) || !known(capture.sample_ps)) return {};
    return *flight + *capture.sample_ps;
}

const SlewDerating* derating(const ProtocolCapture& capture, const ProtocolEye& eye) {
    if (!positive(eye.slew_mv_per_ps) || !positive(capture.reference_slew_mv_per_ps)) return nullptr;
    const double slew = std::min(*eye.slew_mv_per_ps, *capture.reference_slew_mv_per_ps);
    const SlewDerating* selected = nullptr;
    double previous = 0;
    for (const auto& row : capture.receiver.derating) {
        if (!known(row.min_mv_per_ps) || *row.min_mv_per_ps <= previous ||
            !known(row.setup_ps) || !known(row.hold_ps)) return nullptr;
        previous = *row.min_mv_per_ps;
        if (previous <= slew) selected = &row;
    }
    return selected;
}

// Work in tap coordinates. Setup consumes the left edge, hold the right.
// Keep all intercepts until the lane-wide maximin tap has been selected.
struct WindowBuilder {
    ProtocolWindow window;
    std::vector<int> slopes;
    bool incomplete = false;

    void add(const DdrObservation& row, ProtocolCheck result, int slope = 0) {
        result.rank = row.rank;
        result.corner = row.corner;
        if (!result.margin) incomplete = true;
        else if (slope > 0) {
            const double lower = -*result.margin;
            if (!window.min_ps || lower > *window.min_ps) window.min_ps = lower;
        } else if (slope < 0) {
            const double upper = *result.margin;
            if (!window.max_ps || upper < *window.max_ps) window.max_ps = upper;
        }
        window.checks.push_back(std::move(result));
        slopes.push_back(slope);
    }

    void missing(const DdrObservation& row, const std::string& signal, std::string reason) {
        auto result = check(signal, "evidence", "", {}, {}, {}, true);
        result.comparison.clear();
        result.reason = std::move(reason);
        add(row, std::move(result));
    }

    void capture(const DdrObservation& row, const DdrState& state, const ProtocolCapture& input) {
        const bool ca = window.direction == "ca";
        const auto& model = input.receiver;
        const auto sample = sample_time(input);
        if (input.eyes.empty() || (!ca && input.eyes.size() != 8))
            missing(row, input.reference.name, ca ? "missing CA crossings" : "expected eight DQ crossings");
        if (!nonnegative(row.switching_outputs) || std::trunc(*row.switching_outputs) != *row.switching_outputs ||
            !nonnegative(row.ssn_ps_per_output) || !nonnegative(row.ssn_mv_per_output)) {
            missing(row, input.reference.name, "missing SSN model");
            return;
        }
        const double noise_ps = *row.switching_outputs * *row.ssn_ps_per_output;
        const double noise_mv = *row.switching_outputs * *row.ssn_mv_per_output;
        std::set<std::string> signals;
        for (const auto& eye : input.eyes) {
            const auto& signal = eye.data.name;
            const auto path = delay(eye.data);
            const auto* delta = derating(input, eye);
            const auto vref = ca ? eye.threshold_mv : state.vref_dq_mv;
            if (!signals.insert(signal).second || signal == input.reference.name ||
                !known(path) || !known(sample) || !known(eye.open_ps) || !known(eye.close_ps) ||
                !known(vref) || !known(eye.threshold_mv) || !delta) {
                missing(row, signal, "missing or invalid path, crossing, reference, threshold or slew table");
                continue;
            }
            // Conservative displacement of both edges for a threshold change.
            // ODT-specific crossings and levels are supplied by the caller.
            const double erosion = noise_ps + std::abs(*vref - *eye.threshold_mv) / *eye.slew_mv_per_ps;
            const double relative = *sample - *path;
            Number setup, hold;
            if (known(model.setup_ps)) setup = *model.setup_ps + *delta->setup_ps;
            if (known(model.hold_ps)) hold = *model.hold_ps + *delta->hold_ps;
            add(row, check(signal, ca ? "tIS" : "tDS", "ps", model.source,
                           relative - *eye.open_ps - erosion, setup, true), 1);
            add(row, check(signal, ca ? "tIH" : "tDH", "ps", model.source,
                           *eye.close_ps - relative - erosion, hold, true), -1);
            Number headroom;
            if (known(eye.low_mv) && known(eye.high_mv))
                headroom = std::min(*vref - *eye.low_mv, *eye.high_mv - *vref) - noise_mv;
            add(row, check(signal, "eye_height", "mV", model.source, headroom,
                           nonnegative(model.min_eye_mv) ? model.min_eye_mv : Number{}, true));
        }
        if (window.direction == "write") {
            const auto ck = sample_time(row.ca);
            Number offset;
            if (known(ck) && known(sample)) offset = *sample - *ck;
            add(row, check(input.reference.name, "DQS-CK_min", "ps", row.leveling_source,
                           offset, row.min_dqs_ck_ps, true), 1);
            add(row, check(input.reference.name, "DQS-CK_max", "ps", row.leveling_source,
                           offset, row.max_dqs_ck_ps, false), -1);
        }
    }

    ProtocolWindow finish(std::vector<double> taps) {
        if (taps.empty() || !std::all_of(taps.begin(), taps.end(), [](double t) { return std::isfinite(t); }))
            missing({}, window.lane, "missing legal training taps");
        if (incomplete || !window.min_ps || !window.max_ps) {
            window.status = "unassessed";
            window.min_ps.reset();
            window.max_ps.reset();
            // A partial window cannot establish the selected tap.
            for (std::size_t i = 0; i < slopes.size(); ++i) {
                auto& c = window.checks[i];
                if (slopes[i] == 0 || !c.margin) continue;
                c.status = "unassessed";
                c.reason = "no common tap assessment";
                c.actual.reset();
                c.margin.reset();
            }
            return std::move(window);
        }
        std::sort(taps.begin(), taps.end());
        taps.erase(std::unique(taps.begin(), taps.end()), taps.end());
        const double left = *window.min_ps;
        const double right = *window.max_ps;
        const auto score = [&](double t) { return std::min(t - left, right - t); };
        double best = taps.front();
        for (const double t : taps) {
            if (score(t) > score(best)) best = t;
            if (left <= t && t <= right) window.passing_taps_ps.push_back(t);
        }
        // Even on failure, show the best attempted setting and its exact limiter.
        window.selected_ps = best;
        window.status = "pass";
        for (std::size_t i = 0; i < slopes.size(); ++i) {
            auto& c = window.checks[i];
            if (slopes[i] != 0) {
                const double shift = slopes[i] * best;
                *c.actual += c.comparison == "minimum" ? shift : -shift;
                *c.margin += shift;
                if (!known(c.actual) || !known(c.margin)) {
                    c.status = "unassessed";
                    c.reason = "nonfinite trained margin";
                    c.margin.reset();
                    combine(window.status, c.status);
                    window.passing_taps_ps.clear();
                    continue;
                }
                c.status = *c.margin >= 0 ? "pass" : "fail";
            }
            combine(window.status, c.status);
            auto record = [&](auto& index) {
                if (!index || *c.margin < *window.checks[*index].margin) index = i;
            };
            if (c.unit == "ps") {
                record(window.worst_timing);
                if (c.constraint.starts_with('t')) record(window.worst_bit);
            } else record(window.worst_voltage);
        }
        return std::move(window);
    }
};

using ObservationKey = std::tuple<std::string, std::string, std::string>;

void assess_lane(const DdrLane& lane, ProtocolComplianceReport& report) {
    std::set<std::string> ranks(lane.ranks.begin(), lane.ranks.end());
    std::set<std::string> corners(lane.corners.begin(), lane.corners.end());
    std::set<std::string> states;
    for (const auto& state : lane.states) states.insert(state.id);
    if (ranks.empty() || corners.empty() || states.empty() || ranks.size() != lane.ranks.size() ||
        corners.size() != lane.corners.size() || states.size() != lane.states.size() ||
        !std::all_of(ranks.begin(), ranks.end(), present) || !std::all_of(corners.begin(), corners.end(), present) ||
        !std::all_of(states.begin(), states.end(), present)) {
        report.issues.push_back(lane.name + ": missing or duplicate rank, corner or state");
        return;
    }
    std::map<ObservationKey, const DdrObservation*> rows;
    for (const auto& row : lane.observations) {
        if (!ranks.contains(row.rank) || !corners.contains(row.corner) || !states.contains(row.state) ||
            !rows.emplace(ObservationKey{row.rank, row.corner, row.state}, &row).second) {
            report.issues.push_back(lane.name + ": duplicate or undeclared capture");
            return;
        }
    }
    for (const auto& state : lane.states) {
        for (const std::string direction : {"read", "write", "ca"}) {
            WindowBuilder builder;
            builder.window.lane = lane.name;
            builder.window.direction = direction;
            builder.window.state = state.id;
            builder.window.odt = state.odt;
            builder.window.vref_dq_mv = state.vref_dq_mv;
            for (const auto& rank : ranks) {
                for (const auto& corner : corners) {
                    const auto found = rows.find({rank, corner, state.id});
                    if (found == rows.end()) {
                        DdrObservation absent;
                        absent.rank = rank;
                        absent.corner = corner;
                        builder.missing(absent, lane.name, "missing rank/corner/state");
                        continue;
                    }
                    const auto& row = *found->second;
                    if (!present(state.odt) || row.measured_odt != state.odt) {
                        builder.missing(row, lane.name, "missing or mismatched ODT capture");
                        continue;
                    }
                    builder.capture(row, state, direction == "read" ? row.read :
                                                direction == "write" ? row.write : row.ca);
                }
            }
            auto window = builder.finish(direction == "read" ? lane.read_taps_ps :
                                         direction == "write" ? lane.write_taps_ps : std::vector<double>{0});
            combine(report.status, window.status);
            report.windows.push_back(std::move(window));
        }
    }
}

}  // namespace

ProtocolPath protocol_path(const XSignalSpec& spec, const XSignalMeasurement& measurement) {
    ProtocolPath path{spec.name, {}, {}, {}};
    if (measurement.name != spec.name || !present(spec.start_pin) || !present(spec.end_pin) ||
        measurement.start_pin != spec.start_pin || measurement.end_pin != spec.end_pin ||
        !measurement.connected || measurement.ambiguous_branch || measurement.polarity_swapped ||
        measurement.status != "pass" || !measurement.delays_declared ||
        !nonnegative(measurement.copper_delay_ps) || !nonnegative(measurement.via_barrel_delay_ps) ||
        !nonnegative(measurement.series_delay_ps)) return path;
    auto declared = [](const EndpointDelay& delay, std::optional<double> override_ps) {
        return delay.declared() && nonnegative(delay.ps) &&
               (override_ps ? delay.source == "override" && delay.ps == override_ps
                            : delay.source == "declared_pad_time");
    };
    if (!declared(measurement.start_package, spec.start_package_delay_ps) ||
        !declared(measurement.end_package, spec.end_package_delay_ps) ||
        measurement.series_components.size() != spec.series_components.size()) return path;

    double series = 0;
    for (std::size_t i = 0; i < measurement.series_components.size(); ++i) {
        const auto& part = measurement.series_components[i];
        const auto& requested = spec.series_components[i];
        if (!part.delay_declared || part.ref != requested.ref || !nonnegative(requested.propagation_delay_ps) ||
            part.propagation_delay_ps != requested.propagation_delay_ps) return path;
        series += part.propagation_delay_ps;
    }
    if (series != measurement.series_delay_ps) return path;
    path.pcb_ps = measurement.copper_delay_ps + series;
    path.via_ps = measurement.via_barrel_delay_ps;
    path.package_ps = *measurement.start_package.ps + *measurement.end_package.ps;
    return path;
}

ChannelMeasurement protocol_channel(const ChannelMask& mask, const DiffPairInspectReport& pair) {
    ChannelMeasurement channel;
    channel.name = pair.intent.name;
    if (!pair.geometry_complete || !pair.polarity_preserved) return channel;
    auto declared = [](const std::optional<DiffPairEndpoint>& pin, double measured) {
        return pin && nonnegative(pin->package_delay_ps) && pin->package_delay_ps == measured;
    };
    if (pair.delay_available &&
        declared(pair.intent.source_p, pair.delay_p.source_package_delay_ps) &&
        declared(pair.intent.load_p, pair.delay_p.load_package_delay_ps) &&
        declared(pair.intent.source_n, pair.delay_n.source_package_delay_ps) &&
        declared(pair.intent.load_n, pair.delay_n.load_package_delay_ps))
        channel.signed_skew_ps = pair.end_to_end_delay_skew_ps;
    if (pair.impedance_available && positive(pair.min_z_diff_ohm) && positive(pair.max_z_diff_ohm) &&
        positive(mask.impedance_ohm) && *pair.min_z_diff_ohm <= *pair.max_z_diff_ohm) {
        channel.impedance_ohm = *mask.impedance_ohm - *pair.min_z_diff_ohm >=
                                *pair.max_z_diff_ohm - *mask.impedance_ohm
                                ? pair.min_z_diff_ohm : pair.max_z_diff_ohm;
    }
    return channel;
}

std::vector<ProtocolComplianceKit> protocol_compliance_kits() {
    std::vector<ProtocolComplianceKit> kits;
    for (std::size_t i = 0; i < std::size(memory_names); ++i) {
        auto& kit = kits.emplace_back();
        kit.protocol = memory_names[i];
        kit.standard_revision = memory_revisions[i];
        kit.kit_revision = "1";
    }
    for (const auto& a : allocations) {
        auto& kit = kits.emplace_back();
        kit.protocol = a.protocol;
        kit.standard_revision = a.standard;
        kit.kit_revision = "1";
        kit.mask = {{"Board screen v1", "ARCHITECTURE.md Table PC1 / " + kit.protocol},
                    {{a.ghz / 2, a.insertion * 0.65, a.reflection + 2},
                     {a.ghz, a.insertion, a.reflection}},
                    a.skew, a.impedance, a.tolerance, a.stub, a.coupling, a.com};
        if (kit.protocol == "USB4 Gen3") {
            kit.mask.return_model = "usb4_gen3_tp3_prime";
            kit.mask.return_source = {a.standard, "Table 3-9, section 3.1.4.1.1 (TP3')"};
            for (auto& point : kit.mask.knots) point.return_db = usb4_return_floor(point.ghz);
        }
    }
    return kits;
}

ProtocolComplianceReport check_protocol_kit(const ProtocolComplianceKit& kit) {
    ProtocolComplianceReport report{kit.protocol, kit.standard_revision, kit.kit_revision, "pass", {}, {}, {}};
    const bool memory = std::find(std::begin(memory_names), std::end(memory_names), kit.protocol)
                        != std::end(memory_names);
    const auto profile = std::find_if(std::begin(allocations), std::end(allocations),
                                      [&](const auto& a) { return kit.protocol == a.protocol; });
    const bool serial = profile != std::end(allocations);
    if (kit.schema_version != 1 || !present(kit.standard_revision) || !present(kit.kit_revision) ||
        (!memory && !serial)) report.issues.emplace_back("unknown protocol or missing revision");
    else if ((memory && (kit.lanes.empty() || !kit.channels.empty())) ||
             (serial && (kit.channels.empty() || !kit.lanes.empty())))
        report.issues.emplace_back("missing or incompatible lane/channel evidence");
    else {
        std::set<std::string> names;
        for (const auto& lane : kit.lanes) {
            if (!present(lane.name) || !names.insert(lane.name).second)
                report.issues.emplace_back("missing or duplicate lane");
            else assess_lane(lane, report);
        }
        for (const auto& channel : kit.channels) {
            if (!present(channel.name) || !names.insert(channel.name).second)
                report.issues.emplace_back("missing or duplicate channel");
            else channel_checks(kit.mask, channel, profile->com.has_value(), report);
        }
    }
    if (!report.issues.empty()) combine(report.status, "unassessed");
    return report;
}

namespace {

// Share one field list between strict kit input and deterministic JSON output.
template<class T>
void fields(T& v, auto field) {
    using Type = std::remove_const_t<T>;
    if constexpr (std::is_same_v<Type, ProtocolComplianceKit>) {
        field("schema_version", v.schema_version);
        field("protocol", v.protocol);
        field("standard_revision", v.standard_revision);
        field("kit_revision", v.kit_revision);
        field("lanes", v.lanes);
        field("mask", v.mask);
        field("channels", v.channels);
    } else if constexpr (std::is_same_v<Type, ProtocolSource>) {
        field("revision", v.revision);
        field("table", v.table);
    } else if constexpr (std::is_same_v<Type, ProtocolPath>) {
        field("name", v.name);
        field("pcb_ps", v.pcb_ps);
        field("package_ps", v.package_ps);
        field("via_ps", v.via_ps);
    } else if constexpr (std::is_same_v<Type, SlewDerating>) {
        field("min_mv_per_ps", v.min_mv_per_ps);
        field("setup_ps", v.setup_ps);
        field("hold_ps", v.hold_ps);
    } else if constexpr (std::is_same_v<Type, ReceiverTiming>) {
        field("source", v.source);
        field("setup_ps", v.setup_ps);
        field("hold_ps", v.hold_ps);
        field("min_eye_mv", v.min_eye_mv);
        field("derating", v.derating);
    } else if constexpr (std::is_same_v<Type, ProtocolEye>) {
        field("data", v.data);
        field("open_ps", v.open_ps);
        field("close_ps", v.close_ps);
        field("slew_mv_per_ps", v.slew_mv_per_ps);
        field("low_mv", v.low_mv);
        field("high_mv", v.high_mv);
        field("threshold_mv", v.threshold_mv);
    } else if constexpr (std::is_same_v<Type, ProtocolCapture>) {
        field("receiver", v.receiver);
        field("reference", v.reference);
        field("sample_ps", v.sample_ps);
        field("reference_slew_mv_per_ps", v.reference_slew_mv_per_ps);
        field("eyes", v.eyes);
    } else if constexpr (std::is_same_v<Type, DdrState>) {
        field("id", v.id);
        field("odt", v.odt);
        field("vref_dq_mv", v.vref_dq_mv);
    } else if constexpr (std::is_same_v<Type, DdrObservation>) {
        field("rank", v.rank);
        field("corner", v.corner);
        field("state", v.state);
        field("measured_odt", v.measured_odt);
        field("read", v.read);
        field("write", v.write);
        field("ca", v.ca);
        field("leveling_source", v.leveling_source);
        field("min_dqs_ck_ps", v.min_dqs_ck_ps);
        field("max_dqs_ck_ps", v.max_dqs_ck_ps);
        field("switching_outputs", v.switching_outputs);
        field("ssn_ps_per_output", v.ssn_ps_per_output);
        field("ssn_mv_per_output", v.ssn_mv_per_output);
    } else if constexpr (std::is_same_v<Type, DdrLane>) {
        field("name", v.name);
        field("ranks", v.ranks);
        field("corners", v.corners);
        field("states", v.states);
        field("read_taps_ps", v.read_taps_ps);
        field("write_taps_ps", v.write_taps_ps);
        field("observations", v.observations);
    } else if constexpr (std::is_same_v<Type, ChannelPoint>) {
        field("ghz", v.ghz);
        field("insertion_db", v.insertion_db);
        field("return_db", v.return_db);
    } else if constexpr (std::is_same_v<Type, ChannelMask>) {
        field("source", v.source);
        field("knots", v.knots);
        field("skew_ps", v.skew_ps);
        field("impedance_ohm", v.impedance_ohm);
        field("tolerance_ohm", v.tolerance_ohm);
        field("stub_mm", v.stub_mm);
        field("crosstalk_db", v.crosstalk_db);
        field("min_com_db", v.min_com_db);
        field("return_model", v.return_model);
        field("return_source", v.return_source);
    } else if constexpr (std::is_same_v<Type, TrioWire>) {
        field("name", v.name);
        field("length_mm", v.length_mm);
        field("package_ps", v.package_ps);
    } else if constexpr (std::is_same_v<Type, CphyTrio>) {
        field("wires", v.wires);
        field("l_ph_mm", v.l_ph_mm);
        field("c_pf_mm", v.c_pf_mm);
        field("intra_gap_w", v.intra_gap_w);
        field("inter_gap_w", v.inter_gap_w);
        field("continuous_return", v.continuous_return);
    } else if constexpr (std::is_same_v<Type, ChannelMeasurement>) {
        field("name", v.name);
        field("samples", v.samples);
        field("signed_skew_ps", v.signed_skew_ps);
        field("impedance_ohm", v.impedance_ohm);
        field("stub_mm", v.stub_mm);
        field("crosstalk_db", v.crosstalk_db);
        field("com_db", v.com_db);
        field("return_plane", v.return_plane);
        if (!std::is_const_v<T> || v.trio) field("trio", v.trio);
    } else if constexpr (std::is_same_v<Type, ProtocolCheck>) {
        field("rank", v.rank);
        field("corner", v.corner);
        field("signal", v.signal);
        field("constraint", v.constraint);
        field("unit", v.unit);
        field("source", v.source);
        field("comparison", v.comparison);
        field("actual", v.actual);
        field("limit", v.limit);
        field("margin", v.margin);
        field("status", v.status);
        field("reason", v.reason);
        field("ghz", v.ghz);
    } else if constexpr (std::is_same_v<Type, ProtocolWindow>) {
        field("lane", v.lane);
        field("direction", v.direction);
        field("state", v.state);
        field("odt", v.odt);
        field("vref_dq_mv", v.vref_dq_mv);
        field("status", v.status);
        field("min_ps", v.min_ps);
        field("max_ps", v.max_ps);
        field("selected_ps", v.selected_ps);
        field("passing_taps_ps", v.passing_taps_ps);
        field("worst_timing", v.worst_timing);
        field("worst_bit", v.worst_bit);
        field("worst_voltage", v.worst_voltage);
        field("checks", v.checks);
    } else if constexpr (std::is_same_v<Type, ProtocolComplianceReport>) {
        field("schema_version", v.schema_version);
        field("assessment", v.assessment);
        field("protocol", v.protocol);
        field("standard_revision", v.standard_revision);
        field("kit_revision", v.kit_revision);
        field("status", v.status);
        field("issues", v.issues);
        field("windows", v.windows);
        field("channel_checks", v.channel_checks);
    }
}

using Json = detail::JsonValue;
using Kind = Json::Kind;

template<class T>
void read_value(const Json& value, T& target) {
    if constexpr (std::is_same_v<T, std::string>) {
        if (value.kind != Kind::String) throw std::invalid_argument("expected string");
        target = value.str_val;
    } else if constexpr (std::is_same_v<T, int>) {
        if (!value.is_int || value.int_val != 1) throw std::invalid_argument("expected schema version 1");
        target = 1;
    } else if constexpr (std::is_same_v<T, double>) {
        if (value.kind != Kind::Number) throw std::invalid_argument("expected number");
        target = value.num_val;
    } else if constexpr (std::is_same_v<T, bool>) {
        if (value.kind != Kind::Bool) throw std::invalid_argument("expected boolean");
        target = value.bool_val;
    } else if constexpr (requires { target.has_value(); }) {
        if (value.kind != Kind::Null) read_value(value, target.emplace());
    } else if constexpr (requires { std::tuple_size<T>::value; }) {
        if (value.kind != Kind::Array || value.arr_val.size() != target.size())
            throw std::invalid_argument("expected three entries");
        for (std::size_t i = 0; i < target.size(); ++i) read_value(value.arr_val[i], target[i]);
    } else if constexpr (requires { target.emplace_back(); }) {
        if (value.kind != Kind::Array) throw std::invalid_argument("expected array");
        for (const auto& item : value.arr_val) read_value(item, target.emplace_back());
    } else {
        if (value.kind != Kind::Object) throw std::invalid_argument("expected object");
        std::size_t count = 0;
        fields(target, [&](const char* key, auto& member) {
            const auto it = value.obj_val.find(key);
            if (it != value.obj_val.end()) {
                read_value(it->second, member);
                ++count;
            } else if constexpr (std::is_arithmetic_v<std::remove_reference_t<decltype(member)>>) {
                throw std::invalid_argument(std::string("missing field: ") + key);
            }
        });
        if (count != value.obj_val.size()) throw std::invalid_argument("unknown protocol kit field");
    }
}

void quote(std::string& out, const std::string& text) {
    constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    out += '"';
}

template<class T>
void write_value(std::string& out, const T& value) {
    if constexpr (std::is_same_v<T, std::string>) quote(out, value);
    else if constexpr (std::is_same_v<T, bool>) out += value ? "true" : "false";
    else if constexpr (std::is_arithmetic_v<T>) {
        if (!std::isfinite(value)) out += "null";
        else {
            char buffer[64];
            const auto result = std::to_chars(std::begin(buffer), std::end(buffer), value);
            out.append(buffer, result.ptr);
        }
    } else if constexpr (requires { value.has_value(); }) {
        if (value) write_value(out, *value);
        else out += "null";
    } else if constexpr (requires { value.begin(); }) {
        out += '[';
        for (const auto& item : value) {
            if (out.back() != '[') out += ',';
            write_value(out, item);
        }
        out += ']';
    } else {
        out += '{';
        fields(value, [&](const char* key, const auto& member) {
            if (out.back() != '{') out += ',';
            quote(out, key);
            out += ':';
            write_value(out, member);
        });
        out += '}';
    }
}

std::string html(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

}  // namespace

ProtocolComplianceKit parse_protocol_kit_json(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    ProtocolComplianceKit kit;
    read_value(root, kit);
    return kit;
}

std::string format_protocol_kit_json(const ProtocolComplianceKit& kit) {
    std::string out;
    write_value(out, kit);
    return out;
}

std::string format_protocol_report_json(const ProtocolComplianceReport& report) {
    std::string out;
    write_value(out, report);
    return out;
}

std::string format_protocol_report_html(const ProtocolComplianceReport& report) {
    std::string out = "<!doctype html><html lang=en><meta charset=utf-8><title>Protocol screen</title>"
                      "<h1>Engineering screen only</h1><p>" + html(report.protocol) + " / " +
                      html(report.standard_revision) + " / kit " + html(report.kit_revision) +
                      " &mdash; " + html(report.status) + "</p>";
    for (const auto& issue : report.issues) out += "<p>" + html(issue) + "</p>";
    auto table = [&](const auto& checks) {
        out += "<table><tr><th>Rank<th>Corner<th>Signal<th>Constraint<th>GHz<th>Actual<th>Limit<th>Bound"
               "<th>Margin<th>Unit<th>Status<th>Source";
        for (const auto& c : checks) {
            out += "<tr><td>" + html(c.rank) + "<td>" + html(c.corner) + "<td>" + html(c.signal) +
                   "<td>" + html(c.constraint);
            for (const auto value : {c.ghz, c.actual, c.limit}) {
                out += "<td>";
                if (value) write_value(out, value);
            }
            out += "<td>" + html(c.comparison) + "<td>";
            if (c.margin) write_value(out, c.margin);
            out += "<td>" + html(c.unit) + "<td>" + html(c.status) + " " + html(c.reason) +
                   "<td>" + html(c.source.revision) + " " + html(c.source.table);
        }
        out += "</table>";
    };
    for (const auto& w : report.windows) {
        out += "<h2>" + html(w.lane) + " / " + html(w.direction) + " / " + html(w.state) +
               " &mdash; " + html(w.status) + "</h2><p>Window (ps) ";
        write_value(out, w.min_ps);
        out += " to ";
        write_value(out, w.max_ps);
        out += ", passing taps ";
        write_value(out, w.passing_taps_ps);
        out += ", selected ";
        write_value(out, w.selected_ps);
        out += "</p><p>ODT " + html(w.odt) + ", VrefDQ (mV) ";
        write_value(out, w.vref_dq_mv);
        const auto bit = w.worst_bit == w.worst_timing ? std::nullopt : w.worst_bit;
        for (const auto index : {w.worst_timing, bit, w.worst_voltage}) {
            if (!index || *index >= w.checks.size()) continue;
            const auto& c = w.checks[*index];
            out += "<br>Limiting " + html(c.constraint) + " on " + html(c.signal) + " / " +
                   html(c.rank) + " / " + html(c.corner) + " ";
            write_value(out, c.margin);
            out += " " + html(c.unit);
        }
        out += "</p>";
        table(w.checks);
    }
    if (!report.channel_checks.empty()) table(report.channel_checks);
    return out + "</html>";
}

}  // namespace kr
