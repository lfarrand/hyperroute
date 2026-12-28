// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Input pin voltage limits in each power state (Plan Item 204).
//
// Conventions:
//  * All voltages are integer microvolts against the common reference pad of the check.
//  * A check belongs to one power state. Its bounds never come from a different state.
//  * Missing data gives `unassessed`. Data that contradicts the board is an error.
//  * The conditions are assumptions of the caller. The check does not predict damage.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "kr/thermal_dc.hpp"

namespace kr {

// One megavolt. The sum of a supply voltage and an offset cannot overflow.
inline constexpr std::int64_t kMaxPinMicrovolts = 1'000'000'000'000;

inline constexpr const char* kPinVoltageAssumptions =
    "The voltage bounds, drive states, pull-up loads and limits are assumptions from the case. "
    "The check requires copper continuity. It does not measure voltage or predict damage.";

enum class PowerState { Startup, Normal, Shutdown };
const char* power_state_name(PowerState state);

enum class DrivePath { DirectStrap, PullUp };
const char* drive_path_name(DrivePath path);

// An inactive source is not at zero volts. It needs voltage bounds like an active source.
enum class DriveState { Unknown, Active, Inactive };
const char* drive_state_name(DriveState state);

enum class PinVoltageVerdict { Pass, PossibleExcess, DefiniteExcess, Unassessed };
const char* pin_voltage_verdict_name(PinVoltageVerdict verdict);

// The reasons for `unassessed`, in report order.
enum class PinVoltageGap {
    DrivePathIncomplete,
    DriveStateUnknown,
    PullUpLoadUnknown,
    InputBoundsMissing,
    SupplyPinMissing,
    SupplyBoundsMissing,
    ReferenceMissing,
    LimitMissing,
    LimitSourceMissing,
    PartNotFitted,
};
const char* pin_voltage_gap_reason_name(PinVoltageGap gap);

struct MicrovoltBounds {
    std::optional<std::int64_t> min_uv;
    std::optional<std::int64_t> max_uv;
};

struct PinVoltageLimit {
    std::optional<std::int64_t> uv;
    std::string source;  // for example, a datasheet with its revision and table
    bool not_applicable = false;  // Requires a source and no numeric value.
};

struct PinDriveSpec {
    std::optional<DrivePath> path;
    std::optional<PadRef> source;  // on the input net for a strap, on the far net for a pull-up
    std::string resistor;          // reference of the pull-up resistor
    DriveState state = DriveState::Unknown;
    bool load_included = false;    // the input bounds include the load on the pull-up
};

struct PinVoltageCheckSpec {
    PowerState state = PowerState::Normal;
    PadRef input;
    MicrovoltBounds input_bounds;
    std::optional<PadRef> supply;
    MicrovoltBounds supply_bounds;
    std::optional<PadRef> reference;
    std::optional<PinDriveSpec> drive;
    PinVoltageLimit maximum;       // fixed maximum
    PinVoltageLimit above_supply;  // offset above the local supply
};

struct PinVoltageCheckResult {
    PinVoltageCheckSpec spec;
    std::string input_net;
    std::string supply_net;
    std::string reference_net;
    std::string source_net;
    PinVoltageVerdict verdict = PinVoltageVerdict::Unassessed;
    std::vector<PinVoltageGap> gaps;

    // Valid unless the verdict is `Unassessed`.
    std::int64_t limit_at_min_supply_uv = 0;
    std::int64_t limit_at_max_supply_uv = 0;
    std::int64_t worst_margin_uv = 0;  // highest input against the limit at the lowest supply
    std::int64_t best_margin_uv = 0;   // lowest input against the limit at the highest supply
    bool maximum_governs = false;      // the fixed maximum sets the limit at the lowest supply
};

// Bind each pin to the board and compare the declared bounds. The result is in the order of
// state, reference and pin for any input order. Throw std::invalid_argument for a pad that is not
// on the board, a drive path that contradicts the copper, invalid bounds or a repeated check.
std::vector<PinVoltageCheckResult> check_pin_voltages(
    const ThermalDcBoard& board, const std::vector<PinVoltageCheckSpec>& specs);

bool pin_voltages_passed(const std::vector<PinVoltageCheckResult>& checks);
std::string pin_voltage_message(const PinVoltageCheckResult& check);
std::string format_pin_voltage_json(const std::vector<PinVoltageCheckResult>& checks);
std::string render_pin_voltage_html(const std::vector<PinVoltageCheckResult>& checks);

}  // namespace kr
