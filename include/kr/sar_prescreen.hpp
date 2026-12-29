// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class SarExposure { head_body_1g, extremity_10g };
enum class SarLiquid { head, body, legacy_body };
enum class SarPhasor { peak, rms };
using SarPoint = std::array<double, 3>;

// X fastest. Each cell contains a constant vector phasor inside the tissue.
// An empty conductivity array selects the target throughout. Otherwise zero
// denotes air and positive entries are local effective conductivities.
struct SarFieldGrid {
    std::array<std::size_t, 3> cells{};
    SarPoint pitch_mm{}, origin_mm{};  // Origin is the minimum corner.
    double frequency_mhz = 0, density_kg_m3 = 0, reference_conducted_mw = 0;
    SarLiquid liquid = SarLiquid::head;
    std::optional<SarPhasor> phasor;
    std::string geometry_pose_id, field_validation_id; // Printable ASCII evidence identifiers.
    std::vector<std::array<std::complex<double>, 3>> electric_v_m;
    std::vector<double> conductivity_s_m;
};

struct SarTransmitter {
    double frequency_mhz = 0, conducted_peak_dbm = 0, duty_cycle = 1;
    std::optional<double> separation_mm, tune_up_tolerance_db;
    std::optional<double> gain_dbi;  // Required for ERP and EIRP comparisons.
    // Smallest gap between this radiating structure and any other active
    // structure, for the simultaneous D04 1 mW route only.
    std::optional<double> nearest_radiator_mm;
    // Independent standalone evidence at maximum drive for simultaneous
    // screening only. Locations must share a frame. For excluded radios use
    // the closest feed/centre location, projected onto the device plane.
    std::optional<double> reported_sar_w_kg;
    std::optional<SarPoint> peak_mm;
    const SarFieldGrid* field = nullptr;  // Borrowed only for the call.
};

struct SarNotice {
    static constexpr bool unvalidated_prescreen_only = true;
    static constexpr std::string_view certification_status =
        "UNVALIDATED_PRESCREEN_NOT_FOR_REGULATORY_SUBMISSION";
    static constexpr std::string_view disclaimer =
        "Accredited lab SAR testing is mandatory for compliance. No safety determination.";
};

struct SarPhantom : SarNotice {
    double epsilon_r = 0, sigma_s_m = 0, density_kg_m3 = 1000;
    std::string_view source;
};

struct SarPeak : SarNotice {
    double w_kg = 0;
    SarPoint centre_mm{};
};

struct SarAbsorption : SarNotice {
    SarPhantom phantom;
    double absorbed_power_w = 0, max_local_w_kg = 0;
    std::optional<SarPeak> peak_1g, peak_10g;
    double reference_relative_error_1g = 0, reference_relative_error_10g = 0;
    bool boundary_truncated_1g = false, boundary_truncated_10g = false;
    std::optional<double> fcc_1g_margin_w_kg, icnirp_10g_margin_w_kg, extremity_10g_margin_w_kg;
};

struct SarChannel : SarNotice {
    double average_mw = 0, d01_threshold_mw = 0;
    bool d01_excluded = false;
    std::optional<double> d04_threshold_mw, d04_ratio, rss102_threshold_mw, rss102_ratio;
    std::optional<bool> d04_excluded, rss102_excluded;
    std::string_view field_provenance = "analytical_bound_only";
    std::optional<SarAbsorption> absorption;
};

struct SarReport : SarNotice {
    std::vector<SarChannel> channels;
    double d01_power_ratio_sum = 0;
    std::optional<double> d01_sar_ratio_sum, worst_splsr, d04_ratio_sum;
    std::optional<bool> simultaneous_excluded, d04_excluded;
    std::string json, summary;
};

class SarPreScreener {
public:
    static SarPhantom phantom(double frequency_mhz, SarLiquid);
    // One portable configuration, all sources simultaneous. Invalid inputs
    // throw std::invalid_argument. Missing evidence never implies exclusion.
    static SarReport screen(std::span<const SarTransmitter>,
                            SarExposure = SarExposure::head_body_1g);
};

} // namespace kr
