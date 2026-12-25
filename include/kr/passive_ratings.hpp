// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Passive component voltage, power, and current rating margin check (Plan Item 342).
//
// Conventions:
//  * Capacitors are checked by working voltage ratio: |V_a - V_b| / rated_voltage_v.
//    When a qualified DC-bias capacitance curve is present in the part cache, the
//    effective capacitance at the working DC voltage is also reported (no extrapolation).
//  * Resistors with a known current or operating power are checked by power ratio:
//    operating_power_w / max_power_w.
//  * Inductors with a known current are checked by current ratio against the lowest
//    qualified current limit among max_current_a, rms_current_a, and saturation_current_a.
//  * Margin factor M >= 1.0 requires ratio <= 1.0 / M. The default factor of 2.0 for
//    each class is an assumption of HyperRoute with no published source.
//  * Rail voltages come from the plan file or net analysis. Any voltage taken from a
//    net name carries an explicit note.
//  * Missing ratings, unqualified (typical-only) ratings, or unknown rail voltages
//    or currents give `unknown` and never `pass`.
//  * Unfitted (DNP) parts are reported as `not_fitted` and excluded from findings.

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "kr/assembly_variant.hpp"
#include "kr/current_sizing.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/part_data.hpp"

namespace kr {

inline constexpr double kDefaultPassiveMarginFactor = 2.0;

inline constexpr const char* kPassiveRatingAssumptions =
    "The default margin factor of 2.0 for capacitors, resistors and inductors is an assumption "
    "of HyperRoute with no published source. Set a margin for each class from your design rules. "
    "Rail voltages taken from a net name carry an explicit note and are not measured values.";

enum class PassivePartKind {
    Capacitor,
    Resistor,
    Inductor,
};

const char* passive_part_type_str(PassivePartKind kind);

enum class PassiveRatingStatus {
    Pass,
    MarginFailed,
    RatingExceeded,
    Unknown,
    NotFitted,
};

const char* passive_rating_status_str(PassiveRatingStatus status);

enum class PassiveRatingFindingCode {
    VoltageExceeded,
    VoltageMargin,
    PowerExceeded,
    PowerMargin,
    CurrentExceeded,
    CurrentMargin,
    Unknown,
};

const char* passive_rating_code_name(PassiveRatingFindingCode code);

struct PassiveMarginLimits {
    double capacitor_voltage_margin = kDefaultPassiveMarginFactor;
    double resistor_power_margin = kDefaultPassiveMarginFactor;
    double inductor_current_margin = kDefaultPassiveMarginFactor;
    bool capacitor_margin_is_default = true;
    bool resistor_margin_is_default = true;
    bool inductor_margin_is_default = true;

    bool operator==(const PassiveMarginLimits&) const = default;
};

struct PassiveRailVoltage {
    double voltage_v = 0.0;
    std::string source;  // Optional provenance, e.g. "U2 TLV75533 output"

    bool operator==(const PassiveRailVoltage&) const = default;
};

struct PassivePartCurrent {
    double current_a = 0.0;
    std::string source;

    bool operator==(const PassivePartCurrent&) const = default;
};

struct PassiveRatingOptions {
    PassiveMarginLimits margins{};
    const PartDataCache* part_cache = nullptr;
    std::map<std::string, PassiveRailVoltage> rail_voltages{};
    std::map<std::string, PassivePartCurrent> part_currents{};
    std::vector<NetCurrentSpec> net_currents{};
    const AssemblyVariantReport* assembly_variant = nullptr;
    bool allow_net_name_voltages = true;
};

struct PassivePartRatingEntry {
    std::string reference;
    std::string value;
    std::string footprint_name;
    std::string mpn;
    std::string layer;
    Vec2 position_um;

    PassivePartKind kind = PassivePartKind::Capacitor;
    bool fitted = true;
    PassiveRatingStatus status = PassiveRatingStatus::Unknown;
    std::optional<PassiveRatingFindingCode> finding_code;

    std::vector<std::string> nets;
    std::optional<double> working_value;       // V (capacitor), W (resistor), A (inductor)
    std::optional<double> rated_value;         // V (capacitor), W (resistor), A (inductor)
    std::optional<double> ratio;               // working_value / rated_value
    double margin_factor = kDefaultPassiveMarginFactor;
    double max_allowed_ratio = 0.5;
    bool margin_is_assumption = true;
    std::string units;                         // "V", "W", or "A"

    std::string rated_field;
    std::string rated_qualification;
    std::string rated_source;
    std::string operating_source;
    bool inferred_from_net_name = false;

    // Auxiliary electrical data (when known).
    std::optional<double> working_current_a;
    std::optional<double> resistance_ohm;
    std::optional<double> nominal_capacitance_f;
    std::optional<double> effective_capacitance_f;
    std::optional<double> dc_bias_retention_ratio;
    std::string dc_bias_qualification;
    std::string dc_bias_source;
    std::string dc_bias_conditions;

    std::vector<std::string> reasons;
    std::vector<std::string> notes;
    std::string message;
};

struct PassiveRatingReport {
    PassiveMarginLimits margins{};
    std::string assumptions = kPassiveRatingAssumptions;
    int total_passives = 0;
    int fitted_count = 0;
    int not_fitted_count = 0;
    int passed_count = 0;
    int margin_failed_count = 0;
    int rating_exceeded_count = 0;
    int unknown_count = 0;
    int net_name_voltage_count = 0;
    int dc_bias_evaluated_count = 0;
    std::vector<PassivePartRatingEntry> parts;

    bool empty() const { return parts.empty(); }
};

// Check every passive part (capacitor, resistor, inductor) on `pcb` against its
// cached qualified ratings and stated class margins. Deterministic canonical order.
// Throws std::invalid_argument if a margin factor is non-finite or < 1.0, or if a
// supplied rail voltage or part current is non-finite (or negative current).
PassiveRatingReport audit_passive_ratings(const KiCadPcb& pcb,
                                          const PassiveRatingOptions& options = {});

std::string format_passive_ratings_json(const PassiveRatingReport& report);
std::string render_passive_ratings_html(const PassiveRatingReport& report);

}  // namespace kr
