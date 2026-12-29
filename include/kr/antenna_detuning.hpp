// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_verify.hpp"
#include "kr/fdtd_radiation.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class DetuningHost { FreeSpace, InEnclosure, OnTable, HandGrip, HeadNextToEar, PocketWear };
enum class HostPart {
    ABS, PC, PA6_GF30, FR4, Glass, Table, LiPo, LcdFrame, OledFrame, UsbCable, Coax,
    Bezel, Seam, Bond, Tissue
};

struct TissueSample {
    double mhz = 0, er = 0, sigma_s_m = 0;
};

// One axis-aligned volume in the cutout frame. Use multiple named boxes for a cable
// path or frame. For a wall above the board, low_nm[2] is the standoff and the
// difference in z is the thickness. Material tolerances are absolute half ranges.
struct HostVolume {
    std::string id;
    HostPart part = HostPart::ABS;
    std::array<std::int64_t, 3> low_nm{}, high_nm{};
    double er = 0, tan_d = 0, er_bound = 0, tan_d_bound = 0;
    std::vector<TissueSample> tissue{};  // Explicit, one value per sweep frequency.
};

struct DetuningScene {
    std::string id;
    DetuningHost host = DetuningHost::FreeSpace;
    std::vector<HostVolume> volumes;
};

struct DetuningBand {
    double low_mhz = 0, high_mhz = 0, max_step_mhz = 0;
    double limit_db = -10, reference_ohm = 50;
};

struct DetuningBound {
    double frequency_mhz, s11_db, efficiency_db;
};

struct DetuningUncertainty {
    // Zero explicitly means inapplicable or bounded at zero. Missing means unknown.
    std::optional<DetuningBound> mesh, calibration, repositioning, material;
};

struct DetuningCapture {
    DetuningScene scene;
    std::string manifest_sha256, acquisition;  // Unique run or calibrated capture ID.
    std::string s1p;  // Touchstone 1.x bytes, or supply one-port EM samples below.
    std::vector<Em3dSample> samples;
    double reference_ohm = 0;  // Required for EM samples.
    // Each source identifies this scene's field acquisition. Supply all in-band
    // bins in order. Never derive radiated power from a one-port capture.
    std::vector<FdtdRadiation> fields;
    std::string field_manifest_sha256;
    DetuningUncertainty uncertainty;
};

struct DetuningMatch {
    double f0_mhz, worst_s11_db, mismatch_loss_db;
    bool covers_band;
    // Contiguous threshold interval about the deepest sampled dip. Absent if clipped.
    std::optional<double> lower_mhz, upper_mhz, bandwidth_mhz;
};

struct DetuningShift {
    double delta_f0_mhz, worst_s11_degradation_db, mismatch_loss_delta_db;
    std::optional<double> bandwidth_loss_mhz, bandwidth_loss_percent;
    // Worst paired in-band drop at the same frequency. Pattern change is the
    // maximum absolute change in linear directivity on registered directions.
    std::optional<double> total_efficiency_drop_db, radiation_efficiency_drop_db;
    std::optional<double> max_directivity_change;
};

struct DetuningResult {
    std::string id, status = "unassessed", reason;
    DetuningUncertainty uncertainty;
    std::optional<DetuningMatch> match;
    std::optional<DetuningShift> shift;
    std::optional<double> minimum_total_efficiency_db;
};

struct DetuningReport {
    std::vector<DetuningResult> states;  // Free space first, then by ID.
    std::optional<bool> all_cover_band;
    bool free_space_tuning_fails_installed = false;
    // Rigid translation of measured passbands, including free space. An empty
    // intersection calls for a wider match. No target for incomplete evidence.
    std::optional<bool> common_shift_possible;
    std::optional<double> target_free_space_f0_mhz;
    std::vector<std::string> efficiency_order;  // Best first, only for disjoint bounds.
};

class AntennaDetuningSweep {
public:
    AntennaDetuningSweep(std::string_view pcb, const Em3dCutout&, std::vector<double> mhz, DetuningBand);
    // IEC/IEEE 62209-1528:2020 Table 2 homogeneous simulator, 4 MHz to 10 GHz.
    // Opt in explicitly. This is neither anatomical tissue nor a measured grip.
    std::vector<TissueSample> phantom() const;
    const std::string& cutout() const { return cutout_; }
    std::string manifest(const DetuningScene&) const;
    DetuningReport analyze(const std::vector<DetuningCapture>&) const;

private:
    std::string cutout_;
    std::vector<double> mhz_;
    DetuningBand band_;
};

}  // namespace kr
