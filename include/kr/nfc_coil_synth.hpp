// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class NfcShape { Rectangle, RoundedRectangle, Circle };
enum class NfcMode { Iso14443A, Iso14443B, Iso15693, NfcF };
enum class NfcDrive { Differential, SingleEnded };

struct NfcPoint {
    std::int64_t x_nm, y_nm;
    bool operator==(const NfcPoint&) const = default;
};

struct NfcWinding {
    NfcShape shape = NfcShape::Rectangle;
    std::int64_t width_nm = 40000000, height_nm = 40000000;  // Outside copper, excluding leads.
    std::int64_t corner_nm = 6000000, trace_nm = 500000, gap_nm = 300000;
    std::int64_t thickness_nm = 35000, layer_spacing_nm = 1600000;
    double substrate_er = 4.2;
    int turns = 4;  // Per wound layer. A single winding returns on the back.
    bool stacked = false;
};

struct NfcCoil {
    double l_h, r_ac_ohm, cp_f;  // Series RL shunted by terminal capacitance.
};

struct NfcExtraction {
    double l_h, r_ac_ohm, frequency_hz;
};

struct NfcFerrite {
    double mu_real, mu_loss, thickness_mm;
    double participation;  // Characterized magnetic energy fraction in the sheet before insertion.
};

struct NfcEnvironment {
    std::optional<double> metal_distance_mm;
    double keepout_mm = 5, metal_contact_k = 0.55, metal_q = 8;
    std::optional<NfcFerrite> ferrite;
    double min_sheet_mm = 0.2, min_mu = 40, max_mu = 150, max_mu_loss = 3;
};

struct NfcLink {
    double k;  // Signed coaxial coupling at zero additional separation.
    double separation_mm = 0, tilt_deg = 0, load_ohm = 20;
};

struct NfcCoilSpec {
    NfcWinding winding;
    std::optional<NfcCoil> external;  // Measured bare coil, skips layout.
    std::optional<NfcExtraction> peec;  // Independent isolated extraction at the carrier.
    NfcEnvironment environment;
    NfcMode mode = NfcMode::Iso14443A;
    NfcDrive drive = NfcDrive::Differential;
    double target_ohm = 20, driver_ohm = 20, drive_rms_v = 1;
    double target_q = 0;  // Zero selects the mode starting point.
    double sideband_hz = 0;  // Zero selects the mode offset.
    double max_sideband_loss_db = 12;
    double l_emc_h = 220e-9, pole_hz = 20e6;
    double rx_top_ohm = 90000, rx_bottom_ohm = 10000;
    double capacitor_limit_rms_v = 50, capacitor_limit_rms_a = 1;
    NfcCoil peer{1.52e-6, 2, 5e-12};
    double peer_radius_mm = 20;
    std::vector<NfcLink> sweep{{0}, {0.02}, {0.05}, {0.1}, {0.2}};
};

struct NfcCoupling {
    double k, mutual_h, reflected_ohm, load_rms_v;
    double peak_hz, bandwidth_hz, loaded_q;
};

struct NfcTank {
    int legs;
    double l_emc_h, c_emc_f, c_s_f, r_q_ohm;  // Each leg.
    double c_p_match_f, ideal_total_f;  // Across the pair.
    double target_q, loaded_q, bandwidth_hz, peak_hz, sideband_loss_db;
    double receiver_rms_v, max_cap_rms_v, max_cap_rms_a;
};

struct NfcCoilResult {
    std::vector<NfcPoint> front, back;  // Each runs from its feed to the shared plated hole.
    double wheeler_h{}, greenhouse_h{}, discrepancy_pct{}, r_dc_ohm{};
    std::optional<double> circular_h;  // Additional radial estimate for a single circular layer.
    double interturn_f{}, substrate_f{}, srf_hz{};
    NfcCoil bare{}, installed{};
    NfcTank tank{};
    std::vector<NfcCoupling> coupling;
    std::string kicad_mod, spice_deck, json;
};

class NfcCoilSynthesizer {
public:
    static constexpr double frequency_hz = 13560000;
    // Throws std::invalid_argument for unsafe, out-of-domain or unrealizable requests.
    static NfcCoilResult synthesize(const NfcCoilSpec& spec);
};

}  // namespace kr
