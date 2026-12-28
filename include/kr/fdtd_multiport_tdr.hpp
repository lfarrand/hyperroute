// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_port.hpp"

namespace kr {

using FdtdMatrix = std::vector<std::vector<std::complex<double>>>;  // [receiver][drive]

struct FdtdNetworkPort {
    FdtdPort gap;  // No extra shunt load. Use the same band and frequencies at all ports.
    int polarity = 1;  // +1 measures signal relative to ground, -1 reverses both waves.
};

struct FdtdScattering {
    double hz;
    FdtdMatrix s;
    double isolation_floor;  // Linear amplitude bound on each coefficient, including coupling.
};

struct FdtdQuality {
    double reciprocity_error, sigma_max;
};

// Throw for an invalid sweep, |Sij-Sji| > 0.02 or sigma_max > 1.01.
FdtdQuality check_fdtd_scattering(const FdtdScattering&);

struct FdtdNetwork {
    std::vector<FdtdNetworkPort> ports;
    std::vector<FdtdScattering> bins;
    std::string json() const;
    void write_snp(const std::filesystem::path&) const;  // Also writes <stem>.json.
};

// The caller supplies the measured isolation floor. The solver also bounds
// truncation from the residual port signal relative to the incident spectrum.
FdtdNetwork solve_fdtd_multiport(const FieldMesh&, const FdtdRequest&,
                                 const std::vector<FdtdNetworkPort>&, double isolation_floor);

enum class FdtdPairOrder { adjacent, interleaved };  // Item 59, 1-2/3-4 or 1-3/2-4.
// Equal real references. Blocks in [d1,d2,c1,c2] order are dd, dc, cd, cc.
FdtdScattering fdtd_mixed_mode(const FdtdScattering&, FdtdPairOrder);

struct FdtdImpedance {
    double hz, condition;  // 2-norm condition number of I-S.
    // [0][0] and [1][0] correspond to item 407 z11 and z21. No value below noise.
    std::vector<std::vector<std::optional<std::complex<double>>>> ohms;
};
FdtdImpedance fdtd_to_z(const FdtdScattering&, const std::vector<double>& z0);

enum class FdtdWindow { rectangular, hann };
struct FdtdStep {
    double time_s, reflection;
    std::optional<double> distance_m, ohms;
};
struct FdtdTdr {
    double assumed_dc, rise_s, alias_period_s, time_limit_s;
    FdtdWindow window;
    std::optional<double> speed_m_s, resolution_m;
    std::vector<FdtdStep> samples;
};

// Supply bins df, 2df, ..., Ndf and an explicit real DC reflection.
// Only the positive half of the centred alias interval is reported.
FdtdTdr fdtd_tdr(const std::vector<FdtdScattering>& bins, std::size_t port, double z0,
                 double dc, FdtdWindow window, std::optional<double> speed_m_s);

}  // namespace kr
// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_accel.hpp"

namespace kr {

using FdtdMatrix = std::vector<std::vector<std::complex<double>>>;  // [receiver][drive]

struct FdtdNetworkPort {
    FdtdPort gap;  // No extra shunt load. Use the same band and frequencies at all ports.
    int polarity = 1;  // +1 measures signal relative to ground, -1 reverses both waves.
};

struct FdtdScattering {
    double hz;
    FdtdMatrix s;
    double isolation_floor;  // Linear amplitude bound on each coefficient, including coupling.
};

struct FdtdQuality {
    double reciprocity_error, sigma_max;
};

// Throw for an invalid sweep, |Sij-Sji| > 0.02 or sigma_max > 1.01.
FdtdQuality check_fdtd_scattering(const FdtdScattering&);

struct FdtdNetwork {
    std::vector<FdtdNetworkPort> ports;
    std::vector<FdtdScattering> bins;
    std::string json() const;
    void write_snp(const std::filesystem::path&, std::string_view provenance = {}) const;  // Also writes <stem>.json.
};

// The caller supplies the measured isolation floor. The solver also bounds
// truncation from the residual port signal relative to the incident spectrum.
FdtdNetwork solve_fdtd_multiport(const FieldMesh&, const FdtdRequest&,
                                 const std::vector<FdtdNetworkPort>&, double isolation_floor);
// Start each drive with a fresh field kernel. Report the last drive's device.
FdtdNetwork solve_fdtd_multiport(const FieldMesh&, const FdtdRequest&, const std::vector<FdtdNetworkPort>&,
                                 double isolation_floor, const FdtdOptions&, FdtdProfile&);

enum class FdtdPairOrder { adjacent, interleaved };  // Item 59, 1-2/3-4 or 1-3/2-4.
// Equal real references. Blocks in [d1,d2,c1,c2] order are dd, dc, cd, cc.
FdtdScattering fdtd_mixed_mode(const FdtdScattering&, FdtdPairOrder);

struct FdtdImpedance {
    double hz, condition;  // 2-norm condition number of I-S.
    // [0][0] and [1][0] correspond to item 407 z11 and z21. No value below noise.
    std::vector<std::vector<std::optional<std::complex<double>>>> ohms;
};
FdtdImpedance fdtd_to_z(const FdtdScattering&, const std::vector<double>& z0);

enum class FdtdWindow { rectangular, hann };
struct FdtdStep {
    double time_s, reflection;
    std::optional<double> distance_m, ohms;
};
struct FdtdTdr {
    double assumed_dc, rise_s, alias_period_s, time_limit_s;
    FdtdWindow window;
    std::optional<double> speed_m_s, resolution_m;
    std::vector<FdtdStep> samples;
};

// Supply bins df, 2df, ..., Ndf and an explicit real DC reflection.
// Only the positive half of the centred alias interval is reported.
FdtdTdr fdtd_tdr(const std::vector<FdtdScattering>& bins, std::size_t port, double z0,
                 double dc, FdtdWindow window, std::optional<double> speed_m_s);

}  // namespace kr
