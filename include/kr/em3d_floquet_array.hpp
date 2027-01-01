// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace kr {
using FloquetPoint = std::array<double, 3>;
using FloquetWave = std::complex<double>;
struct PeriodicMesh {
    int attribute = 0;
    std::vector<FloquetPoint> vertices_m;
    std::vector<std::array<std::size_t, 3>> triangles;
};
struct PeriodicPair {
    PeriodicMesh donor, receiver;
};
enum class FloquetPolarization { TE, TM, RHCP, LHCP };
struct FloquetOrder {
    int m = 0, n = 0;
    FloquetPolarization polarization = FloquetPolarization::TE;
};
struct FloquetCell {
    // Primitive vectors (pitch_x,0), (offset_x,pitch_y). Use half-pitch
    // offset and sqrt(3)/2 height for an equilateral triangular lattice.
    double pitch_x_m = 0, pitch_y_m = 0, offset_x_m = 0;
    std::array<PeriodicPair, 2> sides;
    int top_attribute = 0, bottom_attribute = 0;
    std::vector<FloquetOrder> orders;  // Incident fundamental first.
    double reference_spacing_m = 0;
    // Optional grounded substrate for the TM surface-wave phase-match check.
    double substrate_dk = 1, substrate_height_m = 0;
};
struct FloquetScan {
    double frequency_hz, theta_deg, phi_deg;
};
struct FloquetChannel {
    FloquetOrder order;
    double kx, ky;
    FloquetWave kz;  // exp(-j kz z), negative imaginary for evanescent orders.
    bool propagating;
};
struct FloquetRequest {
    FloquetScan scan;
    std::string palace_json;  // Palace boundaries for a mesh in metres.
    std::vector<FloquetChannel> channels;
};
struct FloquetS {
    FloquetWave reflection, transmission;  // Unit-power waves in air.
};
struct FloquetResult {
    FloquetScan scan;
    FloquetWave gamma_active, s21;
    std::optional<double> ipd_deg;  // Principal delay relative to the same air spacing.
    double outgoing_power;          // Sum over requested propagating channels only.
    // Grating lobes use the full lattice. The TM phase-match diagnostic
    // checks the requested harmonics. Blindness also requires |Gamma| >= 0.95.
    bool grating_lobe, surface_wave_match, scan_blind;
};
// Use the same polarization basis as the incident wave for open Palace orders.
// The adapter checks both polarizations even if the caller selects only one.
FloquetRequest prepare_floquet(const FloquetCell&, FloquetScan);
std::vector<FloquetS> read_floquet_waves(const FloquetRequest&, std::istream&);
using FloquetSolver = std::function<std::vector<FloquetS>(const FloquetRequest&)>;
std::vector<FloquetResult> sweep_floquet(const FloquetCell&, const std::vector<FloquetScan>&,
                                         const FloquetSolver&);
// Exact lossless air / uniform slab / air reference for TE or TM.
FloquetS floquet_slab(FloquetScan, FloquetPolarization, double dk, double thickness_m);

// Check the payload size before you allocate the full S matrix and field samples.
inline constexpr std::size_t array_budget_bytes = 256 * 1024 * 1024;
std::size_t finite_array_bytes(std::size_t rows, std::size_t columns, std::size_t observations,
                               std::size_t budget = array_budget_bytes);

struct FiniteArray {
    std::size_t rows = 0, columns = 0;
    std::vector<FloquetPoint> positions_m;  // Row-major port order throughout.
    std::vector<FloquetWave> scattering;    // Full matrix, common real reference impedance.
    std::vector<double> taper;              // Nonnegative voltage amplitudes. Zero = matched outage.
    unsigned phase_bits = 0;                // Zero for continuous phase.
    // Complex embedded field in a common polarization and common phase origin
    // per unit incident wave, other ports matched. One vector per observation.
    std::vector<std::vector<FloquetWave>> embedded;
    std::vector<bool> sidelobe_region;  // Optional mask in observation order.
    std::size_t memory_cap_bytes = array_budget_bytes;
};
struct ActiveArray {
    std::vector<FloquetWave> incident, reflected, field;
    // Absent for an unexcited port. Infinite VSWR for |active S| >= 1.
    std::vector<std::optional<FloquetWave>> active_s;
    std::vector<std::optional<double>> vswr;
    std::optional<double> sidelobe_db;
    // Row-major VSWR map. An inactive element has no defined ratio.
    std::size_t rows = 0, columns = 0;
    std::optional<double> vswr_at(std::size_t row, std::size_t column) const;
};
ActiveArray synthesize_active_array(const FiniteArray&, FloquetScan steering);
}  // namespace kr
