// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/capacitor_aging_audit.hpp"

#include "kr/pdn_impedance.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

// The board supplies the controller settings. Use the fitted parts from the PDN audit.
struct RailModel {
    AgingBuck buck;
    std::string can_ref;
};

RailModel read_buck(const PdnRailImpedanceReport& rail, std::string_view json) {
    if (!rail.target_voltage_v || !rail.target_current_step_a || !rail.target_impedance_ohm)
        throw std::invalid_argument("Supply a complete PDN target for " + rail.rail_net);
    if (rail.capacitors.size() != 2 || rail.skipped_unknown_capacitor_count)
        throw std::invalid_argument("The aging model needs one electrolytic and one MLCC on " + rail.rail_net);

    using detail::JsonValue;
    JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error) || root.kind != JsonValue::Kind::Object)
        throw std::invalid_argument("Invalid aging model for " + rail.rail_net + ". " + error);
    auto& fields = root.obj_val;
    const auto number = [&](const std::string& key, std::optional<double> fallback = {}) {
        const auto field = fields.extract(key);
        if (!field && fallback) return *fallback;
        if (!field || field.mapped().kind != JsonValue::Kind::Number)
            throw std::invalid_argument("Supply a number for " + key + " on " + rail.rail_net);
        return field.mapped().num_val;
    };
    const auto part = [&](const std::string& key) -> const PdnCapacitorBranch& {
        const auto field = fields.extract(key);
        if (field && field.mapped().kind == JsonValue::Kind::String) {
            for (const auto& cap : rail.capacitors)
                if (cap.reference == field.mapped().str_val) return cap;
        }
        throw std::invalid_argument("Supply a fitted " + key + " reference on " + rail.rail_net);
    };
    const auto& can = part("can");
    const auto& mlcc = part("mlcc");
    if (&can == &mlcc) throw std::invalid_argument("Use different references for the can and the MLCC.");

    AgingBuck b{};
    b.input_v = number("input_v");
    b.output_v = *rail.target_voltage_v;
    b.hz = number("hz");
    b.inductor_h = number("inductor_h");
    b.series_ohm = number("series_ohm");
    b.load_a = number("load_a");
    b.step_a = *rail.target_current_step_a;
    b.rise_s = number("rise_s");
    b.gain_per_ohm_s = number("gain_per_ohm_s");
    b.zero_s = number("zero_s");
    b.pole_s = number("pole_s");
    b.slope_a_per_s = number("slope_a_per_s");
    b.step_phase = number("step_phase");
    b.can = {can.nominal_capacitance_f, number("can_esr_ohm", can.esr_ohm), number("can_esl_h", can.esl_h)};
    b.ceramic = {mlcc.nominal_capacitance_f, number("mlcc_esr_ohm", mlcc.esr_ohm),
                 number("mlcc_esl_h", mlcc.esl_h)};
    b.curve = {number("bias_fraction", mlcc.dc_bias_retention_ratio), number("temperature_fraction", 1),
               number("percent_per_decade"), number("test_v_rms")};
    b.ripple_limit_v = number("ripple_limit_v", *rail.target_impedance_ohm * b.step_a);
    b.droop_limit_v = number("droop_limit_v");
    b.impedance_limit_ohm = *rail.target_impedance_ohm;
    b.check_hz = {b.hz, 2 * b.hz};
    if (!fields.empty()) throw std::invalid_argument("Unknown aging field " + fields.begin()->first);
    return {b, can.reference};
}

// Keep the regulator, planes, mount and copper paths from the board audit.
double pin_peak(const PdnRailImpedanceReport& rail, const RailModel& model, const AgingCorner& c) {
    double peak = 0;
    for (const auto& pin : rail.pins) {
        auto network = pin.network;
        for (auto& branch : network.capacitors) {
            const auto& part = branch.reference == model.can_ref ? c.can : c.ceramic;
            branch.effective_capacitance_f = part.farads;
            branch.esr_ohm = part.esr_ohm;
            branch.esl_h = part.esl_h;
        }
        const auto sweep = analyze_pdn_pin_network(network, rail.min_freq_hz, rail.max_freq_hz,
                                                   kPdnDefaultPointsPerDecade, rail.target_impedance_ohm, false);
        peak = std::max(peak, sweep.max_impedance_ohm);
    }
    if (!std::isfinite(peak) || peak <= 0) throw std::invalid_argument("No valid PDN peak on " + rail.rail_net);
    return peak;
}

std::string corner_note(const AgingCorner& c, const AgingBuck& b, double peak, const std::string& label) {
    const double worst = *std::max_element(c.impedance_ohm.begin(), c.impedance_ohm.end());
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << label << std::fixed << std::setprecision(1) << " ripple=" << c.ripple_v * 1000 << " mV"
      << std::setprecision(0) << " droop=" << c.droop_v * 1000 << " mV"
      << std::setprecision(2) << " MLCC=" << c.ceramic.farads * 1e6 << " uF"
      << " can=" << c.can.farads * 1e6 << " uF ESR=" << c.can.esr_ohm * 1000 << " mOhm"
      << " pair margin=" << (b.impedance_limit_ohm - worst) * 1000 << " mOhm"
      << " PDN margin=" << (b.impedance_limit_ohm - peak) * 1000 << " mOhm";
    if (c.ripple_breach) s << ", ripple breach";
    if (c.droop_breach) s << ", droop breach";
    if (c.impedance_breach) s << ", pair impedance breach";
    if (peak > b.impedance_limit_ohm) s << ", PDN impedance breach";
    return s.str();
}
}  // namespace

std::string audit_capacitor_aging(const KiCadPcb& pcb, PdnImpedanceReport& pdn, unsigned years) {
    constexpr std::string_view prefix = "hyperroute.aging.";
    std::map<std::string, std::string_view> models;
    for (const auto& property : pcb.properties) {
        if (!property.key.starts_with(prefix)) continue;
        if (!models.emplace(property.key.substr(prefix.size()), property.value).second)
            throw std::invalid_argument("Duplicate board property " + property.key);
    }
    if (models.empty()) throw std::invalid_argument("Supply a hyperroute.aging.NET board property for --aging-years.");

    std::string text;
    for (auto& rail : pdn.rails) {
        const auto model = models.extract(rail.rail_net);
        if (!model) continue;
        const auto input = read_buck(rail, model.mapped());
        const auto result = rail_aging(input.buck, years);
        if (!result) throw std::invalid_argument("Cannot simulate the aging model for " + rail.rail_net);
        const auto note = [&](const std::string& line) {
            rail.notes.push_back(line);
            text += rail.rail_net + " " + line + "\n";
        };
        if (result->small_signal_warning)
            note("Check the small-signal capacitance. The AC test level is at least 1 Vrms.");
        const std::string labels[] = {"Nominal", "Day-1 DC-Biased", "Year-" + std::to_string(years) + " Aged"};
        for (std::size_t i = 0; i < result->corners.size(); ++i) {
            const auto& corner = result->corners[i];
            note(corner_note(corner, input.buck, pin_peak(rail, input, corner), labels[i]));
        }
    }
    if (!models.empty()) throw std::invalid_argument("Unknown aging rail " + models.begin()->first);
    return text;
}

std::vector<PulseScreen> screen_pulse_holdup(std::span<const PulseStorage> parts, double initial_v,
                                             double current_a, double rise_s,
                                             std::span<const double> durations_s) {
    std::vector<PulseScreen> rows;
    for (double duration : durations_s) {
        auto& row = rows.emplace_back();
        row.duration_s = duration;
        double best = std::numeric_limits<double>::infinity();
        for (const auto& part : parts) {
            const auto result = pulse_holdup(part, initial_v, current_a, rise_s, duration);
            if (!result) throw std::invalid_argument("Invalid pulse or storage rating.");
            row.results.push_back(*result);
            if (result->sufficient && result->drop_v < best) {
                best = result->drop_v;
                row.least_drop = result->kind;
            }
        }
    }
    return rows;
}
}  // namespace kr
