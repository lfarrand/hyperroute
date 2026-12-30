// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// One operating state per request. No automatic market or equipment-class selection.
enum class RfProfile {
    unspecified, fcc_247_dts, fcc_247_fhss, fcc_249, fcc_517_indoor, fcc_519_handheld,
    en_300_328_non_hopping, en_300_328_fhss, en_300_220_duty, en_302_065_generic,
    rss_247_dts, rss_247_indoor_ap, rss_247_indoor_client
};
enum class RfAntenna { unknown, PCB_IFA, Chip, Monopole, Dipole, Patch };
enum class RfService { unspecified, BLE, WiFi, LoRa, LTE_M, NB_IoT, GNSS };

struct RfLayout {
    // Grant drawing and host revision identifiers for the respective constraints.
    std::string dimensions, stackup, keepout, feed_trace, ground_plane;
};

struct RfGrant {
    std::string dated_grant_id;
    RfAntenna grant_antenna_type = RfAntenna::unknown;
    std::optional<double> grant_max_gain_dbi, host_min_separation_mm;
    std::optional<bool> co_located_tx_allowed;
    RfLayout approved;
};

struct RfEmission {
    // Calibrated average bin at the transmitter reference plane. Gain already
    // includes mismatch. Span covers the frequencies represented by this bin.
    std::optional<double> conducted_dbm, insertion_loss_db, realized_gain_dbi;
    double span_mhz = 0;
};

struct RfUwbBin {
    double mhz = 0;
    std::optional<double> mean_eirp_dbm_mhz;
    std::optional<double> gps_eirp_dbm;  // Separate measurement, RBW >= 1 kHz.
};

// Row-major full-sphere cells of equal angular width (theta, phi), in order
// from the north pole. Each cell contains two orthogonal linear powers.
// For active EIS, supply the two positive threshold powers in mW.
struct RfSphere {
    std::size_t theta_count = 0, phi_count = 0;
    std::vector<std::array<double, 2>> cells;
};

struct RfOta {
    std::optional<double> total_efficiency;  // At antenna input, includes mismatch.
    RfSphere realized_gain, measured_eirp_mw, active_eis_mw;
    std::optional<double> rx_sensitivity_dbm, desense_db;
    std::string active_rx_test_id;

    // Directional downlink. Peer EIRP includes all transmit-side gains/losses.
    RfService service = RfService::unspecified;
    std::optional<double> peer_eirp_dbm, rx_directional_gain_dbi, distance_m;
    double path_exponent = 2, extra_loss_db = 0, required_margin_db = 0;
};

struct RfRegulatoryOtaInput {
    RfProfile profile = RfProfile::unspecified;
    std::string dated_evidence_id, operating_state;
    double frequency_mhz = 0;
    std::optional<double> conducted_dbm, insertion_loss_db, peak_realized_gain_dbi;
    std::optional<double> occupied_mhz, bandwidth_6db_mhz, bandwidth_20db_mhz, duty_percent;
    std::optional<unsigned> hopping_channels;  // Non-overlapping.
    // Supply actual measured bins, never infer peak density from total power.
    std::optional<double> conducted_dbm_3khz, conducted_dbm_500khz, conducted_dbm_mhz;
    std::optional<double> eirp_dbm_mhz, peak_eirp_dbm_50mhz;
    std::vector<RfUwbBin> uwb_spectrum;

    RfGrant grant;
    RfAntenna antenna_type = RfAntenna::unknown;
    RfLayout host;
    std::optional<bool> co_located_tx;
    std::optional<double> separation_mm;
    std::array<RfEmission, 4> harmonics{};  // 2f0 through 5f0.
    struct Edge { double mhz; RfEmission bin; };
    std::vector<Edge> band_edges;
    RfOta ota;
};

struct RfOtaFinding {
    std::string name, status;
    std::optional<double> value, limit, margin;  // Negative margin indicates risk.
};

struct RfRegulatoryOtaReport {
    static constexpr bool prescreen_only = true;
    static constexpr std::string_view disclaimer = "NOT_ACCREDITED_CERTIFICATION_LAB_TESTING_REQUIRED";
    std::string profile, dated_evidence_id, operating_state, dated_grant_id, active_rx_test_id, service;
    // Triage for grantee review only. Never a decision by an issuing authority.
    std::string grant_review = "unassessed";
    std::vector<RfOtaFinding> findings;
    std::vector<std::string> lab_cases;

    std::string to_json() const;
    std::string to_html() const;
};

class RfRegulatoryOtaScreener {
public:
    static RfRegulatoryOtaReport screen(const RfRegulatoryOtaInput&);
};

}  // namespace kr
