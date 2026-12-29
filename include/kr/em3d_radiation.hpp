// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_contract.hpp"
#include "kr/fdtd_radiation.hpp"

#include <array>
#include <complex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

using EmPoint = std::array<double, 3>;
using EmPhasor = std::complex<double>;

struct Em3dFeed {
    // Explicit XY contacts. The two facing stackup surfaces set the gap in Z.
    // For a coplanar gap give the two facing pad edges. Signed normal is
    // +/-1, +/-2 or +/-3 for X, Y or Z, pointing into the device.
    Em3dPort terminals;
    std::string kind = "lumped";  // lumped, balanced, microstrip or coax
    int normal = 1;
    double width_um = 0, ohm = 50, offset_um = 0;
    bool shell_closed = false;
    double henry = 0, farad = 0;  // Passive parallel branches only. Zero omits the branch.
};

struct Em3dObject {
    // A finite off-board solid. A conductor must name its electrical net.
    std::string name, net;
    EmPoint low_um{}, high_um{};
    double dk = 1, df = 0, conductivity_s_m = 0;
};

struct Em3dRadiationScene {
    std::vector<double> frequencies_hz;
    std::vector<Em3dFeed> feeds;
    std::vector<Em3dObject> objects;
    std::vector<Em3dFeed> loads;  // Passive parallel RLC terminations across a resolved gap.
    std::string boundary = "PML_8";  // Or ABC with order 1 or 2.
    unsigned order = 2;
    double padding_um = 0, pitch_um = 0, copper_s_m = 5.8e7;
    std::optional<double> plating_um;
    EmPoint origin_um{};
};

// Version 2 encloses an uncut version 1 board, in the same right-handed frame.
std::string export_em3d_radiation(std::string_view pcb, const Em3dRadiationScene&);

struct PolarizedField {
    // Peak r*E (V), exp(+jwt), outgoing radial phase removed.
    EmPhasor e_theta, e_phi;
};

struct FarFieldGrid {
    // Uniform theta from 0 through pi, phi from 0 up to but excluding 2*pi.
    // Theta-major, then increasing phi. A cut is not a sphere.
    unsigned theta_intervals = 0, phi_count = 0;
    std::vector<PolarizedField> fields;
};

struct RadiationPower {
    double incident_w = 0, accepted_w = 0, resolution_w = 0;
    std::optional<double> loss_w, flux_w;
    bool calibrated = false, converged = false;
};

struct FarFieldSample {
    double theta, phi, watts_per_sr;
    PolarizedField field;
    EmPhasor co, cross;
    std::optional<EmPhasor> rhcp, lhcp;
    std::optional<double> axial_ratio_db, directivity, ieee_gain, realized_gain;
    std::optional<double> rhcp_gain, lhcp_gain;  // Realized, linear.
};

struct FarFieldMetrics {
    EmPhasor s11;
    double s11_db = 0, vswr = 0, radiated_w = 0;
    std::optional<double> eta_rad, eta_tot;
    FdtdGain gain = FdtdGain::unresolved;
    std::vector<FarFieldSample> sphere;
    // Indices into sphere. E and H are the XZ and YZ great circles.
    std::vector<std::size_t> e_plane, h_plane, azimuth;
};

FarFieldMetrics far_field_metrics(const FarFieldGrid&, EmPhasor s11, const RadiationPower&);

struct ImpedanceBand {
    double low_hz, high_hz;
    double bandwidth_hz() const { return high_hz - low_hz; }
};
struct ImpedanceBands {
    std::vector<ImpedanceBand> minus10_db, minus6_db;
};
ImpedanceBands impedance_bands(const std::vector<double>& hz, const std::vector<EmPhasor>& s11);

struct UwbResponse {
    std::vector<EmPhasor> impulse;
    std::vector<double> delay_s;
    double gdv_s, sff;
};
// Uniform frequency bins of the complex transfer and the incident pulse spectrum.
UwbResponse uwb_response(const std::vector<double>& hz, const std::vector<EmPhasor>& transfer,
                         const std::vector<EmPhasor>& pulse);

struct RadiationBin {
    std::string source;
    EmPoint origin_m{};
    double hz = 0;
    EmPhasor s11{};
    FarFieldGrid grid;
    RadiationPower power;
};

// Read one drive from the offline adapter. Independent losses and calibration
// must be supplied before gain can be released.
std::vector<RadiationBin> read_em3d_far_field(std::string_view json);
bool radiation_converged(const std::vector<RadiationBin>& coarse, const std::vector<RadiationBin>& fine);

// Stream a single frequency at the same Yee steps as FdtdHuygens.
class PolarizedHuygens {
public:
    PolarizedHuygens(const FieldMesh&, const FdtdRequest&, FdtdBox, double hz, EmPoint origin_m);
    void sample(const FdtdResult&);
    FarFieldGrid pattern(unsigned theta_intervals, unsigned phi_count) const;
    double flux_w() const;

private:
    struct Face {
        std::size_t node;
        int normal;
        double area, weight;
        EmPoint centre;
        std::array<EmPhasor, 4> tangents{};
    };
    std::vector<Face> faces_;
    std::array<std::size_t, 3> stride_{};
    std::size_t nodes_ = 1, steps_ = 0;
    double hz_, dt_ = 0;
};

// One port solve for all frequencies, normalized to a real 1 W incident wave.
std::vector<RadiationBin> solve_polarized_fdtd(const FieldMesh&, const FdtdRequest&, const FdtdPort&,
                                               FdtdBox, std::string_view source, EmPoint origin_m,
                                               unsigned theta_intervals = 36, unsigned phi_count = 72);

}  // namespace kr
