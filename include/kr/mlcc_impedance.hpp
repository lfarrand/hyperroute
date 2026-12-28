// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pdn_cavity.hpp"

#include <functional>
#include <istream>

namespace kr {

struct MlccCondition {
    std::string part;
    double bias_v = 0, temperature_c = 0, ac_rms_v = 0;
    bool operator==(const MlccCondition&) const = default;
};

enum class MlccFormat { TerminalRX, ReflectionS11, ShuntS21, SeriesS21 };
enum class MlccPlane { Unknown, Assembly, PartTerminals };
enum class MlccFixture { Unknown, Included, Removed, Direct };

struct MlccMeasurement {
    MlccCondition condition;
    MlccPlane plane = MlccPlane::Unknown;
    MlccFixture fixture = MlccFixture::Unknown;
    std::string source;
    MlccFormat format = MlccFormat::TerminalRX;
    bool calibrated = false;
    std::string port_order;  // Use "11" or "11 21 12 22" for Touchstone.
    double z0_ohm = 0;
    double max_frequency_ratio = 0;
    double uncertainty_ohm = -1;  // Radius of the complex error disk at the terminals.
};

struct MlccSample {
    double hz;
    std::complex<double> z;
};

// Only the AC solvers accept this type. It has no equivalent in the step solver.
class MlccTable {
public:
    // Supply rows of Hz, R and X separated by spaces, or a Touchstone 1 file.
    static MlccTable read(std::istream& input, const MlccMeasurement& measurement);
    const MlccMeasurement& measurement() const { return measurement_; }
    const std::vector<MlccSample>& samples() const { return samples_; }
    std::complex<double> at(double hz, const MlccCondition& condition) const;

private:
    explicit MlccTable(const MlccMeasurement& m) : measurement_(m) {}
    MlccMeasurement measurement_;
    std::vector<MlccSample> samples_;
};

struct MlccAcRequest {
    std::string reference;
    MlccCondition condition;
    double min_hz = 0, max_hz = 0;
    std::optional<double> target_ohm;
    std::vector<MlccSample> withheld;  // Independent terminal data at the same condition.
};

struct MlccError {
    double hz, table_relative, rlc_relative;
};

enum class MlccTarget { None, Below, Uncertain, Above };

struct MlccPoint {
    double hz = 0;
    std::complex<double> z, rlc_z;
    std::optional<std::complex<double>> z21;
    std::map<std::string, std::complex<double>> currents_a;  // For a 1 A load.
    std::string dominant_capacitor, mode;
    double uncertainty_ohm = 0;
    MlccTarget target = MlccTarget::None;
};

struct MlccSweep {
    MlccMeasurement measurement;
    std::vector<MlccPoint> points, peaks, crossings;
    std::optional<double> target_ohm;
    std::vector<MlccError> errors;
    double max_table_relative = 0, max_rlc_relative = 0;
    bool table_improves_estimate = false;
};

MlccSweep sweep_mlcc_pin(const PdnPinNetwork& net, const MlccTable& table, const MlccAcRequest& request);
MlccSweep sweep_mlcc_cavity(const KiCadPcb& pcb, const PdnCavityRequest& ports,
                            const PdnRailImpedanceReport& rail, const MlccTable& table,
                            const MlccAcRequest& request);

namespace detail {
// The solver returns the diagonal entry of the inverse circuit matrix at the changed branch.
struct MlccSolution {
    MlccPoint point;
    std::complex<double> inverse_diagonal;
};
using MlccSolve = std::function<MlccSolution(double hz, std::complex<double> mounted_z)>;
MlccSweep sweep_mlcc(const std::vector<PdnCapacitorBranch>& caps, const MlccTable& table,
                     const MlccAcRequest& request, const std::vector<double>& mode_hz,
                     const MlccSolve& solve);
}  // namespace detail
}  // namespace kr
