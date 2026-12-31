// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kr::protection {

struct Screen {
    static constexpr const char* scope = "Offline pre-screen only. No safety or mains regulatory certification.";
    // The model can give findings after an assessment. Review each finding.
    bool assessed = false;
    std::vector<std::string> findings;
    std::string summary() const;
    bool operator==(const Screen&) const = default;
};

// Strictly increasing abscissas. No extrapolation.
using Curve = std::vector<std::pair<double, double>>;
struct Trip {
    std::string source;
    Curve seconds_by_amp; // Upper clearing-time envelope at the operating corner.
    double hold_a = 0;    // Guaranteed continuous region below curve.
    double breaking_a = 0, max_voltage_v = 0, path_limit_a2s = 0;
};
struct Clearing : Screen {
    std::optional<double> trip_s; // Empty if no guaranteed action within exposure.
    double i2t_a2s = 0;
    bool operator==(const Clearing&) const = default;
};

struct ChipFuse {
    Trip trip;
    Curve rating_fraction_by_c;
    double rated_a = 0, rated_inrush_a2s = 0, open_min_ohm = 0;
};
// Rectangular prospective short at the device. The clearing integral
// bounds let-through up to first action, excluding subsequent leakage.
struct Port {
    double v = 0, ambient_c = -300, normal_a = 0, fault_a = 0, exposure_s = 0;
};
struct PortResult : Clearing {
    double allowed_a = 0, drop_v = 0, residual_a = 0, residual_w = 0, residual_j = 0;
    std::optional<double> residual_c; // The PPTC model holds this temperature after trip.
    bool operator==(const PortResult&) const = default;
};
PortResult chip_fuse(const ChipFuse&, const Port&, double inrush_a2s);

struct Pptc {
    Trip trip;
    Curve hold_a_by_c;
    double r1_max_ohm = 0, hot_c = -300, theta_c_w = 0;
};
PortResult pptc(const Pptc&, const Port&, double series_ohm, double drop_budget_v);

enum class Tap { unknown, input, output };
struct EFuse {
    std::string source;
    Curve theta_c_w_by_vias;
    double limit_a = 0, shutdown_c = -300, thermal_j_c = 0;
    double divider_fraction = 0, pg_rise_v = 0, pg_fall_v = 0;
    Tap tap = Tap::unknown;
};
struct EFuseResult : Screen {
    double steady_c = 0, pg_fault_v = 0, limited_w = 0, i2t_a2s = 0, heat_j = 0;
    std::optional<double> shutdown_s; // Latching version after entering current limit.
    double theta_c_w = 0; // Use the board curve at the specified via count.
    bool operator==(const EFuseResult&) const = default;
};
EFuseResult efuse(const EFuse&, const Port&, unsigned thermal_vias, double output_short_v);

struct Mov {
    std::string source;
    double rating_rms_v = 0, nominal_1ma_v = 0, low_1ma_v = 0, alpha = 0;
    double theta_c_w = 0, capacity_j_c = 0;
};
// Use thermal_link for a TMOV. Use coupled_ptc only for a PTC in thermal contact with the MOV.
enum class Disconnect { unknown, none, thermal_link, coupled_ptc };
struct Tov {
    double line_rms_v = 0, fault_rms_v = 0, ambient_c = -300, exposure_s = 0;
    Disconnect disconnect = Disconnect::unknown;
    double disconnect_c = -300;
    // Guaranteed upper bound on MOV dissipation after the PTC operates.
    std::optional<double> ptc_residual_w;
    std::optional<Trip> upstream; // Absent means no upstream clearing credit.
};
struct Heating : Screen {
    double rms_a = 0, watts = 0, asymptote_c = 0;
    std::optional<double> to_180_s, to_300_s; // Uninterrupted TOV.
    std::optional<double> action_s;
    bool cleared_by_upstream = false; // Otherwise action_s denotes local thermal protection.
    double peak_c = 0, final_c = 0, residual_j = 0, i2t_a2s = 0;
    bool operator==(const Heating&) const = default;
};
struct MovResult : Screen {
    double voltage_ratio = 0;
    Heating nominal, low;
    bool operator==(const MovResult&) const = default;
};
// Screen the voltage ratio and the disconnect per IEC 62368-1 Annex G.8.
// Use the NIST power law at both knees. The 180 and 300 C markers apply to this model only.
MovResult broken_neutral(const Mov&, const Tov&);

// Approximate the loaded IEC 61000-4-5 combination wave. Supply a measured or bounded
// prospective short-current waveform (s,A) and effective source impedance.
// Initial line crest stays constant over the pulse. Ideal rectifier.
struct Surge {
    Curve short_a_by_s;
    double source_ohm = 0, bridge_ohm = 0, bulk_f = 0, initial_v = 0, rating_v = 0;
    std::optional<double> mov_series_ohm;
    double mov_limit_j = 0;
};
struct SurgeResult : Screen {
    double open_peak_v = 0, bare_bulk_v = 0, protected_bulk_v = 0, mov_j = 0;
    bool operator==(const SurgeResult&) const = default;
};
SurgeResult surge(const Mov&, const Surge&);

} // namespace kr::protection
