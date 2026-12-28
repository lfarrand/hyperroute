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

enum class FdtdGain { valid, unresolved, imbalance, invalid_port };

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
};

// Stream consecutive Yee frames starting at step 1. Storage scales with
// surface area in cells times the number of frequencies, independent of duration.
class FdtdHuygens {
public:
    FdtdHuygens(const FieldMesh&, const FdtdRequest&, FdtdBox, std::string source,
                const std::vector<double>& frequencies_hz);
    void sample(const FdtdResult&);
    // Give peak-phasor powers with the same 2/N DFT normalisation as the port.
    FdtdRadiation pattern(std::size_t channel, FdtdPower, unsigned theta_intervals = 36,
                          unsigned phi_count = 72) const;

private:
    struct Panel {
        std::size_t node;
        int normal;
        double sign, area, weight;
        std::array<double, 3> centre;
    };
    struct Spectrum {
        double hz;
        // Tangential J_a, J_b, M_a, M_b for each panel, in cyclic axis order.
        std::vector<std::array<std::complex<double>, 4>> currents;
    };
    std::string source_;
    std::array<std::size_t, 3> stride_{};
    std::size_t nodes_ = 1, steps_ = 0;
    double dt_ = 0;
    std::vector<Panel> panels_;
    std::vector<Spectrum> spectra_;
};

struct FdtdRadiationRequest {
    FdtdBox box;
    std::string source;
    // Supply the dissipated power for each port frequency, including any load.
    std::vector<double> losses_w;
    double resolution_w;
    // Default to the full port list. Select one index or repeat at minimum |S11|.
    std::optional<std::size_t> channel{};
    bool resonance = false;
};

std::vector<FdtdRadiation> solve_fdtd_radiation(const FieldMesh&, const FdtdRequest&,
                                               const FdtdPort&, const FdtdRadiationRequest&);

}  // namespace kr
