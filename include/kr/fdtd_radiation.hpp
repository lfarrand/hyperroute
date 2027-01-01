// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_port.hpp"

#include <array>
#include <complex>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct FdtdMaterials;
struct FdtdMaterialBudget;

struct FdtdBox {
    // Mesh nodes. Enclose the entire source and all scatterers with an air gap.
    std::array<std::size_t, 3> low, high;
};

struct FdtdPower {
    double incident_w, accepted_w, loss_w, resolution_w;
};

struct FdtdDirectionSample {
    double theta, phi, watts_per_sr;  // Radians from +z and from +x towards +y.
    std::optional<double> directivity, realised_gain;  // Linear ratios.
};

enum class FdtdGain { valid, unresolved, imbalance, invalid_port, provisional };

struct FdtdPowerSnapshot {
    double accepted_w, flux_w;
    std::optional<double> loss_w;
};

struct FdtdPowerDrift {
    // Signed changes from the prefix to the end, relative to final accepted power.
    double delta_accepted, delta_flux, delta_loss, max_power_drift;
    bool provisional;
    bool operator==(const FdtdPowerDrift&) const = default;
};

inline constexpr double fdtd_power_drift_limit = 0.02;

// Both cuts use the full record's 2/N scale. Missing loss or a weak denominator
// leaves the comparison unresolved. This tests sensitivity, not efficiency error.
std::optional<FdtdPowerDrift> fdtd_power_drift(FdtdPowerSnapshot prefix, FdtdPowerSnapshot end,
                                              double resolution_w, double limit = fdtd_power_drift_limit);

struct FdtdRadiation {
    std::string source;
    std::string limits = "Free-space far field of the specified source. Modelled losses only. "
                         "Not an EMC screen or a regulatory test.";
    double hz = 0;
    FdtdPower power{};
    double radiated_w = 0, flux_w = 0, flux_error_w = 0, budget_error_w = 0;
    std::optional<double> efficiency;
    FdtdGain gain = FdtdGain::unresolved;
    std::vector<FdtdDirectionSample> pattern;
    // Absent without a loss monitor or if the lossy edges exceeded its
    // surface-sized storage budget. An absent drift means unresolved.
    std::optional<double> dielectric_loss_w;
    std::optional<FdtdPowerDrift> power_drift;
    double conductor_loss_w = 0, magnetic_loss_w = 0;
};

// Stream consecutive Yee frames starting at step 1. Pass the driving port
// to monitor the gap and lossy edges. Keep this accumulator across a local
// checkpoint and feed it the resumed frames in order. No field frames are kept.
class FdtdHuygens {
public:
    FdtdHuygens(const FieldMesh&, const FdtdRequest&, FdtdBox, std::string source,
                const std::vector<double>& frequencies_hz, const FdtdPort* port = nullptr);
    void sample(const FdtdResult&);
    // Give peak-phasor powers with the same 2/N DFT normalisation as the port.
    FdtdRadiation pattern(std::size_t channel, FdtdPower, unsigned theta_intervals = 36,
                          unsigned phi_count = 72) const;

    // Finish a streamed port solve using the matching final reflection bin.
    FdtdRadiation port_pattern(std::size_t channel, const FdtdBin&, double resolution_w,
                               std::optional<double> loss_w = {},
                               double limit = fdtd_power_drift_limit,
                               const FdtdMaterialBudget* materials = nullptr) const;

private:
    struct Panel {
        std::size_t node;
        int normal;
        double sign, area, weight;
        std::array<double, 3> centre;
    };
    struct LossEdge {
        std::size_t node;
        int axis;
        double weighted_volume;
    };
    struct Gap {
        std::size_t node, base;
        double width, previous = 0, mid = 0;
    };
    struct StripPower {
        std::complex<double> voltage{};
        double accepted = 0, load = 0;
    };
    struct Spectrum {
        double hz;
        // Tangential J_a, J_b, M_a, M_b for each panel, in cyclic axis order.
        std::vector<std::array<std::complex<double>, 4>> currents;
        std::vector<std::complex<double>> electric;
        std::vector<StripPower> strips;
        std::complex<double> drive{};
        double prefix_flux = 0;
        std::optional<double> prefix_loss;
    };
    void sample_gap(const FdtdResult&);
    FdtdRadiation far_field(std::size_t channel, unsigned nt, unsigned np) const;
    double flux(const Spectrum&, double scale) const;
    std::optional<double> dielectric_loss(const Spectrum&, double scale) const;
    std::string source_;
    std::array<std::size_t, 3> stride_{};
    std::size_t nodes_ = 1, steps_ = 0;
    double dt_ = 0;
    std::size_t duration_, boundary_;
    std::optional<FdtdBand> band_;
    double pulse_width_ = 0, z0_ = 0, load_conductance_ = 0;
    std::vector<Gap> gaps_;
    std::vector<double> lengths_;
    std::vector<LossEdge> edges_;
    bool loss_available_ = true;
    std::vector<Panel> panels_;
    std::vector<Spectrum> spectra_;
};

struct FdtdRadiationRequest {
    FdtdBox box;
    std::string source;
    // Empty selects measured dielectric and resistive load loss. A supplied
    // final total still sets the budget, but cannot supply missing history.
    std::vector<double> losses_w;
    double resolution_w;
    // Default to the full port list. Select one index or repeat at minimum |S11|.
    std::optional<std::size_t> channel{};
    bool resonance = false;
    double power_drift_limit = fdtd_power_drift_limit;
    const FdtdMaterials* materials = nullptr; // Borrow for both the sweep and any replay.
};

std::vector<FdtdRadiation> solve_fdtd_radiation(const FieldMesh&, const FdtdRequest&,
                                               const FdtdPort&, const FdtdRadiationRequest&);

}  // namespace kr
