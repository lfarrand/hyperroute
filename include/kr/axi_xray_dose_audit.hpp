// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::axi_xray {

enum class Family { Unknown, Flash, EEPROM, FRAM };
enum class Stage { Unknown, Incoming, AXI, CT, Rework, Proposed };
enum class Basis { Unknown, MilliGraySi, GrayAir };
enum class Decision { Hold, Accept, Reject };

// Supply integer bounds in mGy. Round the lower bound down and the upper bound up.
struct Interval {
    std::int64_t min_mgy = -1;
    std::int64_t max_mgy = -1;
    bool operator==(const Interval&) const = default;
};

// Use only for calibrated absorbed dose in microgray of silicon.
std::optional<Interval> outward_mgy(std::int64_t min_ugy_si, std::int64_t max_ugy_si);

struct Lifetime {
    std::string device_instance_id;
    std::uint64_t device_lifetime = 0;
    auto operator<=>(const Lifetime&) const = default;
};

struct Exposure {
    std::string exposure_id;
    std::string unit_serial;
    Lifetime device;
    Stage stage = Stage::Unknown;
    std::string machine_id;
    std::string beam_recipe;
    std::string calibration_id;
    std::int64_t time_s = -1;
    Basis basis = Basis::Unknown;
    std::optional<Interval> die_dose;
    bool operator==(const Exposure&) const = default;
};

// Use one clock for scans, calibration and machine or tube service.
// The calibration certifies absorbed die dose in mGy(Si) for this recipe.
struct Calibration {
    std::string machine_id;
    std::string beam_recipe;
    std::int64_t calibrated_s = -1;
    std::int64_t valid_through_s = -1;
};

struct Retention {
    Family family = Family::Unknown;
    std::string retention_test_id;
    std::optional<std::int64_t> limit_mgy_si;
};

struct Device {
    Lifetime device;
    Family family = Family::Unknown;
    Retention retention;
    // Use the inspection log to supply these IDs independently of the dose records.
    // Only a confirmed empty history permits a zero initial dose.
    bool history_complete = false;
    std::vector<std::string> history_ids;
    std::string proposed_id;
};

// Supply UTF-8 identifiers and the full service log for the unit's machines.
// An absent machine in the service log means that it had no service.
struct AuditInput {
    std::string unit_serial;
    std::map<std::string, Device> installed; // Key by part reference.
    std::set<Lifetime> retired; // Keep records from removed devices in the log.
    std::map<std::string, Calibration> calibrations;
    std::map<std::string, std::vector<std::int64_t>> service_times_s; // Key by machine.
    std::vector<Exposure> exposures;
};

struct Budget {
    Decision decision = Decision::Hold;
    std::optional<Interval> total;
    std::optional<Interval> remaining; // Negative values show an excess.
};

struct PartReport {
    Lifetime device;
    Family family = Family::Unknown;
    std::string retention_test_id;
    std::optional<std::int64_t> limit_mgy_si;
    Budget without_scan;
    Budget with_scan;
    std::set<std::string> issues;
};

struct Report {
    std::string unit_serial;
    Decision decision = Decision::Hold; // Decision for the proposed scan.
    std::map<std::string, PartReport> parts;
    std::optional<std::string> limiting_without_scan;
    std::optional<std::string> limiting_with_scan;
    std::set<std::string> issues;
    std::string json() const;
};

Report audit(const AuditInput& input);

} // namespace kr::axi_xray
