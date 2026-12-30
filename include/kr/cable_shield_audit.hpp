// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

enum class ShieldConstruction { Custom, S_FTP, F_UTP, S_UTP, DoubleBraidCoax };
enum class ShieldLayer { Overall, TwistedPair, CoaxInner };
enum class ShieldMaterial { Unspecified, Foil, Braid, Spiral };
// PrecisionAnalog includes thermocouple and low-frequency audio service.
enum class ShieldUse { Unspecified, General, PrecisionAnalog, HighSpeed, MotorDrive };
enum class ShieldBond {
    Unspecified, Clamp360, DirectChassis, HybridRC, PigtailToPin, Floating, SignalGround
};
enum class ShieldNet { Unspecified, Shield, Chassis, SignalGround, Active };

struct ShieldRC {
    double resistance_ohm = 0;
    double capacitance_nf = 0;
    double voltage_rating_v = 0;
};

struct ShieldEnd {
    ShieldBond required = ShieldBond::Unspecified;
    std::string permitted_endpoint;  // Qualified pin, shell or chassis stud. Empty for floating.
    ShieldBond observed = ShieldBond::Unspecified;
    std::string endpoint;  // Observed drain destination for PigtailToPin, otherwise the shield bond.
    std::optional<double> pigtail_mm;
    std::optional<ShieldRC> rc;
};

struct ShieldDrain {
    std::string wire;
    int awg = 0;  // Supported drain sizes are 1 through 40 AWG.
    double length_mm = 0;  // Total drain length including exposed pigtails.
    std::optional<bool> installed;  // Independent of the signal-wire inventory.
};

// One entry per required bulkhead, inline connector or splice.
struct ShieldJunction {
    std::string required_pin, observed_pin;
    ShieldNet permitted_net = ShieldNet::Unspecified;
    ShieldNet observed_net = ShieldNet::Unspecified;
    std::optional<bool> continuous;
};

struct CableShieldGroup {
    ShieldLayer layer = ShieldLayer::Overall;
    ShieldMaterial material = ShieldMaterial::Unspecified;
    std::set<std::string> conductors;
    double start_mm = 0, end_mm = 0;  // Covered interval measured from cable end A.
    std::optional<double> braid_coverage_pct;
    std::optional<ShieldDrain> drain;  // Required for either pigtail termination.
    ShieldEnd end_a, end_b;
    std::map<std::string, ShieldJunction> junctions;
};

// Caller-supplied limits for the selected EMI class.
struct ShieldEmiClass {
    std::string id;
    double min_braid_coverage_pct = 0;
    std::optional<double> max_pigtail_mm;
};

struct CableShieldModel {
    std::string cable;
    ShieldConstruction construction = ShieldConstruction::Custom;
    // Wire ID to twisted-pair ID. Use an empty pair ID for an unpaired wire.
    std::map<std::string, std::string> conductors;
    std::map<std::string, CableShieldGroup> groups;
    ShieldUse use = ShieldUse::Unspecified;
    double length_mm = 0;
    double f_max_hz = 0;
    double velocity_factor = 1;  // Free space unless the propagation speed is specified.
    ShieldEmiClass emi;
};

enum class ShieldStatus { Pass, Unassessed, Fail };

struct ShieldFinding {
    ShieldStatus status;
    std::string location;  // A, B, junction or pair ID. Empty for a group or cable finding.
    std::string code;
};

struct ShieldScreen {
    // Additional series term at f_max only. No intrinsic shield impedance is inferred.
    std::optional<double> pigtail_nh, added_impedance_ohm;
};

struct ShieldAssessment {
    ShieldStatus status = ShieldStatus::Pass;
    std::vector<ShieldFinding> findings;
};

struct ShieldGroupResult : ShieldAssessment {
    ShieldScreen end_a, end_b;
};

struct CableShieldReport : ShieldAssessment {
    std::optional<double> lambda_over_20_mm;
    std::map<std::string, ShieldGroupResult> groups;
    std::string json, csv;
};

class CableShieldAuditEngine {
public:
    // The report status includes all groups. Known failures take precedence over
    // incomplete evidence. Identifiers must be single-line UTF-8 text.
    static CableShieldReport audit(const CableShieldModel& cable);
};

}  // namespace kr
